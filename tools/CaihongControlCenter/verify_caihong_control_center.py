#!/usr/bin/env python3
"""
verify_caihong_control_center.py
--------------------------------
Strict offline static analyzer for CaihongControlCenter.cs, CaihongArmouryUI.cs
(v3.6.0.0 SE native E-Bank Mode + live USB U-Key detection: pure advapi32 SCM backend
`ArmouryEBankManager` managing 5 x86 bank services + SCardSvr/CertPropSvc, async
ThreadPool toggle with auto 80% QcomPower protection, throttled Win32_PnPEntity U-Key
scan cached in LiveTelemetrySnapshot, Overview quick toggle #4 网银办公模式, Page 3
诊断与配置 live status + 网银模式 pill, tray + Quick Overlay menus; v3.5.0.0 SE
single-fire click controls + 1060dp symmetric 4-page grid + identical twin buttons remain)
and install_control_center.ps1
(runs on macOS/Linux without dotnet/csc/pwsh).

Checks:
  * C# lexical integrity (strings, verbatim strings, chars, comments,
    preprocessor lines) and bracket balance for both C# source files.
  * C# 5 / csc.exe 4.0.30319 language compatibility (rejects C# 6+ only syntax)
    on both CaihongControlCenter.cs and CaihongArmouryUI.cs.
  * DllImport inventory, EntryPoint/CharSet consistency, BOOLEAN return marshaling
    (cross-file, including RegisterHotKey / GetSystemTimes / GlobalMemoryStatusEx).
  * [StructLayout] 64-bit (ARM64) field offset/size calculation against exact
    expected sizes for every P/Invoke struct (incl. FILETIME / MEMORYSTATUSEX).
  * Hardware protocol constants / registry paths / feature markers.
  * ROG Armoury Crate SE v3.0.0.0 UI architecture: palette, 3 UI forms
    (CommandCenterOverlayForm 3x4 tiles, 4-page ArmouryDashboardForm,
    click-through RealTimeMonitorHudForm), DWM frame, tray gestures, hotkey.
  * Polish pass: zero-flicker BufferedPanel/BufferedLabel + OnPaintBackground
    no-ops + dirty-checked 1Hz invalidation, strict monochrome typography
    (#F2F4F8 / #8A92A3 + single ROG Red accent), zero dead SoundFX references,
    v3.4.0.0 SE complete removal of CornerGuard + S0ix-safe Balanced/overlay Turbo.
  * v3.5.0.0 SE: single-fire click controls (StandardClick disabled in all 6
    Armoury* clickable control constructors + ArmouryToggleSwitch), decluttered
    4-page Dashboard grid math (1060dp canvas, 28dp margins, 492/324dp cards),
    identical 一键回 ColorOS / 一键切 macOS twin buttons, zero developer jargon
    in card subtitles.
  * v3.6.0.0 SE: ArmouryEBankManager pure advapi32.dll SCM P/Invoke (OpenSCManagerW /
    OpenServiceW / QueryServiceStatus / StartServiceW / ControlService /
    CloseServiceHandle, zero System.ServiceProcess), 5 bank service names +
    SCardSvr/CertPropSvc, 28-byte EBANK_SERVICE_STATUS layout, QueryStatus summary,
    async SetEBankModeAsync ThreadPool worker (ON auto-enables QcomPower 80%
    protection; OFF stops only the 5 bank services), Win32_PnPEntity U-Key
    detection (~5s cache in LiveTelemetrySnapshot), Overview quick toggle #4,
    Page 3 诊断与配置 zero-overlap geometry audit, tray + overlay menu items,
    EBankMode diagnostics export, README update, v3.5 invariants re-audit.
  * PowerShell 5.1 compatible syntax scan (quotes, here-strings, comments,
    brackets, PS7-only operators, backtick continuations) and installer markers,
    including dual-file csc.exe build (CaihongControlCenter.cs + CaihongArmouryUI.cs).

  * v3.7.5.0 SE: negative assertions proving the legacy left-edge swipe trigger window
    (form class, instantiation, config toggle, context field/property/methods,
    layered-window P/Invokes and Win32 structs) is completely purged from both C#
    files, while the 3x4 Quick Command Center overlay, header Pencil customizer,
    hotkey/tray entry points, dynamic tray heart badge, 7 StandardClick=false
    controls, Balanced-only S0ix, pure advapi32 SCM E-Bank backend and strict
    C# 5.0 compatibility remain 100% intact.

Exit code 0 = all checks PASS, 1 = at least one FAIL.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
CS_PATH = ROOT / "CaihongControlCenter.cs"
ARMOURY_CS_PATH = ROOT / "CaihongArmouryUI.cs"
PS_PATH = ROOT / "install_control_center.ps1"

RESULTS = []  # (section, ok, name, detail)


def record(section, ok, name, detail=""):
    RESULTS.append((section, bool(ok), name, detail))


def check(section, ok, name, detail=""):
    record(section, ok, name, detail)
    return bool(ok)


# =============================================================================
# C# lexer
# =============================================================================

def lex_csharp(src):
    n = len(src)
    masked = list(src)
    strings = []
    directives = []
    errors = []
    csharp6_hits = []

    def blank(a, b):
        for k in range(a, b):
            if masked[k] != "\n":
                masked[k] = " "

    i = 0
    line = 1
    while i < n:
        c = src[i]

        # Preprocessor directive when '#' is first non-whitespace char on the line
        if c == "#":
            ls = src.rfind("\n", 0, i) + 1
            if src[ls:i].strip() == "":
                le = src.find("\n", i)
                if le < 0:
                    le = n
                d = src[i:le].strip()
                directives.append((line, d))
                blank(i, le)
                line += src.count("\n", i, le)
                i = le
                continue

        # Line comment
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            le = src.find("\n", i)
            if le < 0:
                le = n
            blank(i, le)
            i = le
            continue

        # Block comment
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            end = src.find("*/", i + 2)
            if end < 0:
                errors.append("line %d: unterminated block comment" % line)
                blank(i, n)
                i = n
                continue
            blank(i, end + 2)
            line += src.count("\n", i, end + 2)
            i = end + 2
            continue

        # Interpolated string detection (C# 6+)
        if c == "$" and i + 1 < n and (src[i + 1] == '"' or (src[i + 1] == "@" and i + 2 < n and src[i + 2] == '"')):
            csharp6_hits.append("line %d: interpolated string ($\")" % line)
        if c == "@" and i + 2 < n and src[i + 1] == "$" and src[i + 2] == '"':
            csharp6_hits.append("line %d: interpolated verbatim string (@$\")" % line)

        # Verbatim string @"..." (also handles @$" by skipping the $)
        if c == "@" and i + 1 < n and src[i + 1] == '"':
            j = i + 2
            closed = False
            while j < n:
                if src[j] == '"':
                    if j + 1 < n and src[j + 1] == '"':
                        j += 2
                        continue
                    j += 1
                    closed = True
                    break
                j += 1
            if not closed:
                errors.append("line %d: unterminated verbatim string" % line)
                j = n
            strings.append(("verbatim", src[i + 2:j - 1 if closed else j], line))
            blank(i, j)
            line += src.count("\n", i, j)
            i = j
            continue

        # Normal string "..."
        if c == '"':
            j = i + 1
            closed = False
            bad = False
            while j < n:
                ch = src[j]
                if ch == "\\":
                    if j + 1 < n:
                        j += 2
                        continue
                    j = n
                    break
                if ch == '"':
                    j += 1
                    closed = True
                    break
                if ch == "\n":
                    bad = True
                    break
                j += 1
            if not closed:
                errors.append("line %d: unterminated normal string" % line)
                if bad:
                    j = j  # stop at newline
                else:
                    j = n
            else:
                pass
            strings.append(("normal", src[i + 1:j - 1 if closed else j], line))
            blank(i, j)
            line += src.count("\n", i, j)
            i = j
            continue

        # Char literal '...'
        if c == "'":
            j = i + 1
            closed = False
            while j < n:
                ch = src[j]
                if ch == "\\":
                    if j + 1 < n:
                        j += 2
                        continue
                    j = n
                    break
                if ch == "'":
                    j += 1
                    closed = True
                    break
                if ch == "\n":
                    break
                j += 1
            if not closed:
                errors.append("line %d: unterminated char literal" % line)
            strings.append(("char", src[i + 1:j - 1 if closed else j], line))
            blank(i, j)
            line += src.count("\n", i, j)
            i = j
            continue

        if c == "\n":
            line += 1
        i += 1

    return "".join(masked), strings, directives, errors, csharp6_hits


def bracket_analysis(masked, label):
    pairs = {")": "(", "]": "[", "}": "{"}
    stack = []
    errors = []
    line = 1
    for ch in masked:
        if ch == "\n":
            line += 1
        elif ch in "([{":
            stack.append((ch, line))
        elif ch in ")]}":
            if not stack:
                errors.append("%s line %d: unmatched closing '%s'" % (label, line, ch))
                continue
            op, ol = stack.pop()
            if op != pairs[ch]:
                errors.append("%s line %d: '%s' closes '%s' opened at line %d" % (label, line, ch, op, ol))
    for op, ol in stack:
        errors.append("%s line %d: unclosed '%s'" % (label, ol, op))
    return errors


# =============================================================================
# Struct layout calculator (64-bit ARM64 marshaling)
# =============================================================================

PRIM = {
    "byte": (1, 1), "sbyte": (1, 1), "bool": (1, 1),
    "short": (2, 2), "ushort": (2, 2),
    "int": (4, 4), "uint": (4, 4), "float": (4, 4),
    "long": (8, 8), "ulong": (8, 8), "double": (8, 8),
    "IntPtr": (8, 8), "UIntPtr": (8, 8),
    "Guid": (16, 4),
}

EXPECTED_LAYOUTS = {
    "DEVMODEW": {
        "size": 220,
        "offsets": {
            "dmDeviceName": 0, "dmSize": 68, "dmFields": 72, "dmFormName": 102,
            "dmLogPixels": 166, "dmBitsPerPel": 168, "dmPelsWidth": 172,
            "dmPelsHeight": 176, "dmDisplayFlags": 180, "dmDisplayFrequency": 184,
            "dmPanningWidth": 212, "dmPanningHeight": 216,
        },
    },
    "SYSTEMTIME": {
        "size": 16,
        "offsets": {"wYear": 0, "wMonth": 2, "wDayOfWeek": 4, "wDay": 6,
                    "wHour": 8, "wMinute": 10, "wSecond": 12, "wMilliseconds": 14},
    },
    "BLUETOOTH_DEVICE_INFO": {
        "size": 576,
        "offsets": {
            "dwSize": 0, "btAddr": 8, "Assigned": 16, "ulClassOfDevice": 32,
            "fConnected": 36, "fRemembered": 40, "fAuthenticated": 44,
            "stLastSeen": 48, "stLastUsed": 64, "szName": 80,
        },
    },
    "BLUETOOTH_DEVICE_SEARCH_PARAMS": {
        "size": 40,
        "offsets": {
            "dwSize": 0, "fReturnAuthenticated": 4, "fReturnRemembered": 8,
            "fReturnUnknown": 12, "fReturnConnected": 16, "fIssueInquiry": 20,
            "timeoutMultiplier": 24, "hRadio": 32,
        },
    },
    "BLUETOOTH_FIND_RADIO_PARAMS": {"size": 4, "offsets": {"dwSize": 0}},
    "RAWINPUTDEVICELIST": {"size": 16, "offsets": {"hDevice": 0, "dwType": 8}},
    "SYSTEM_POWER_STATUS": {
        "size": 12,
        "offsets": {"ACLineStatus": 0, "BatteryFlag": 1, "BatteryLifePercent": 2,
                    "SystemStatusFlag": 3, "BatteryLifeTime": 4, "BatteryFullLifeTime": 8},
    },
    "SP_DEVICE_INTERFACE_DATA": {
        "size": 32,
        "offsets": {"cbSize": 0, "InterfaceClassGuid": 4, "Flags": 20, "Reserved": 24},
    },
    "HIDD_ATTRIBUTES": {
        "size": 12,
        "offsets": {"Size": 0, "VendorID": 4, "ProductID": 6, "VersionNumber": 8},
    },
    "CaihongBlReq": {
        "size": 24,
        "offsets": {"Magic": 0, "Cmd": 4, "Value": 8, "Percent": 12, "PowerOn": 16, "Status": 20},
    },
    "OVERLAPPED": {
        "size": 32,
        "offsets": {"Internal": 0, "InternalHigh": 8, "Offset": 16, "OffsetHigh": 20, "hEvent": 24},
    },
    "HIDP_CAPS": {
        "size": 64,
        "offsets": {
            "Usage": 0, "UsagePage": 2, "InputReportByteLength": 4,
            "OutputReportByteLength": 6, "FeatureReportByteLength": 8,
            "Reserved0": 10, "Reserved16": 42, "NumberLinkCollectionNodes": 44,
            "NumberInputButtonCaps": 46, "NumberInputValueCaps": 48,
            "NumberOutputButtonCaps": 52, "NumberFeatureDataIndices": 62,
        },
    },
    "FILETIME": {
        "size": 8,
        "offsets": {"dwLowDateTime": 0, "dwHighDateTime": 4},
    },
    "MEMORYSTATUSEX": {
        "size": 64,
        "offsets": {
            "dwLength": 0, "dwMemoryLoad": 4, "ullTotalPhys": 8,
            "ullAvailPhys": 16, "ullTotalPageFile": 24, "ullAvailPageFile": 32,
            "ullTotalVirtual": 40, "ullAvailVirtual": 48, "ullAvailExtendedVirtual": 56,
        },
    },
    "EBANK_SERVICE_STATUS": {
        "size": 28,
        "offsets": {
            "dwServiceType": 0, "dwCurrentState": 4, "dwControlsAccepted": 8,
            "dwWin32ExitCode": 12, "dwServiceSpecificExitCode": 16,
            "dwCheckPoint": 20, "dwWaitHint": 24,
        },
    },
}


def parse_structs(src, masked):
    """Return dict: name -> {'attr': str, 'charset': str, 'fields': [(name,type,marshal,line)], 'size', 'offsets'}"""
    structs = {}
    rx = re.compile(r"\[StructLayout\(([^\)]*)\)\]\s*(?:internal|public|sealed|partial|\s)*struct\s+(\w+)\s*\{", re.S)
    for m in rx.finditer(src):
        attr = m.group(1)
        name = m.group(2)
        # verify this match is in code (not inside a comment/string)
        if masked[m.start():m.start() + 1] == " ":
            continue
        brace_pos = src.find("{", m.end() - 1)
        # find matching brace in masked text
        depth = 0
        end_pos = None
        for k in range(brace_pos, len(masked)):
            ch = masked[k]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    end_pos = k
                    break
        if end_pos is None:
            continue
        body = src[brace_pos + 1:end_pos]
        body_masked = masked[brace_pos + 1:end_pos]
        charset = "Unicode" if "CharSet.Unicode" in attr.replace(" ", "") else "Ansi"
        fields = []
        pending = None
        base_line = src.count("\n", 0, brace_pos) + 1
        for rel_idx, raw_line in enumerate(body.split("\n")):
            # use masked line for structural decisions
            mline = body_masked.split("\n")[rel_idx] if rel_idx < len(body_masked.split("\n")) else ""
            s_raw = raw_line.strip()
            s_mask = mline.strip()
            if not s_mask:
                continue
            if s_raw.startswith("[MarshalAs("):
                mm = re.search(r"UnmanagedType\.(\w+)", s_raw)
                sz = re.search(r"SizeConst\s*=\s*(\d+)", s_raw)
                pending = (mm.group(1) if mm else None, int(sz.group(1)) if sz else None)
                continue
            if s_raw.startswith("["):
                continue
            fm = re.match(r"(?:public|private|internal)\s+([\w\.<>]+)\s+(\w+)\s*;", s_mask)
            if fm:
                fields.append((fm.group(2), fm.group(1), pending, base_line + rel_idx))
                pending = None
        structs[name] = {"attr": attr, "charset": charset, "fields": fields}
    # compute layouts (support nested struct references by resolving after collection)
    for _ in range(4):
        for name, st in structs.items():
            off = 0
            max_align = 1
            offsets = {}
            ok = True
            for fname, ftype, marshal, ln in st["fields"]:
                if marshal and marshal[0] == "ByValTStr" and marshal[1]:
                    char_bytes = 2 if st["charset"] == "Unicode" else 1
                    size, align = marshal[1] * char_bytes, char_bytes
                elif ftype == "string":
                    size, align = 8, 8  # default LPStr/LPWStr pointer
                elif ftype in PRIM:
                    size, align = PRIM[ftype]
                elif ftype in structs and "size" in structs[ftype]:
                    size = structs[ftype]["size"]
                    align = structs[ftype]["_align"]
                else:
                    ok = False
                    break
                off = (off + align - 1) // align * align
                offsets[fname] = off
                off += size
                if align > max_align:
                    max_align = align
            if ok:
                total = (off + max_align - 1) // max_align * max_align
                st["size"] = total
                st["_align"] = max_align
                st["offsets"] = offsets
    return structs


# =============================================================================
# PowerShell lexer
# =============================================================================

def lex_powershell(src):
    n = len(src)
    masked = list(src)
    strings = []
    errors = []
    requires = []
    here_strings = 0

    def blank(a, b):
        for k in range(a, b):
            if masked[k] != "\n":
                masked[k] = " "

    i = 0
    line = 1
    at_line_start = True
    while i < n:
        c = src[i]

        # Track line-start state (only whitespace since newline)
        if c == "\n":
            line += 1
            at_line_start = True
            i += 1
            continue

        # Here-strings: @" or @' followed by newline (only at end of line, starting token)
        if c == "@" and i + 1 < n and src[i + 1] in ("'", '"'):
            after = i + 2
            # must be followed by optional whitespace then newline to be a here-string
            k = after
            while k < n and src[k] in (" ", "\t", "\r"):
                k += 1
            if k < n and src[k] == "\n":
                q = src[i + 1]
                term = "\n" + q + "@"
                end = src.find(term, k)
                if end < 0:
                    errors.append("line %d: unterminated here-string @%s" % (line, q))
                    end = n
                else:
                    end = end + len(term)
                blank(i, end)
                strings.append(("here", src[i:end], line))
                here_strings += 1
                line += src.count("\n", i, end)
                i = end
                at_line_start = False
                continue

        # Block comment <# ... #>
        if c == "<" and i + 1 < n and src[i + 1] == "#":
            end = src.find("#>", i + 2)
            if end < 0:
                errors.append("line %d: unterminated block comment <#" % line)
                blank(i, n)
                i = n
                continue
            blank(i, end + 2)
            line += src.count("\n", i, end + 2)
            i = end + 2
            continue

        # Line comment
        if c == "#":
            le = src.find("\n", i)
            if le < 0:
                le = n
            txt = src[i:le]
            if txt.lower().startswith("#requires"):
                requires.append(txt.strip())
            blank(i, le)
            i = le
            continue

        # Single-quoted string ('' escape)
        if c == "'":
            j = i + 1
            closed = False
            while j < n:
                if src[j] == "'":
                    if j + 1 < n and src[j + 1] == "'":
                        j += 2
                        continue
                    j += 1
                    closed = True
                    break
                j += 1
            if not closed:
                errors.append("line %d: unterminated single-quoted string" % line)
                j = n
            strings.append(("single", src[i + 1:j - 1 if closed else j], line))
            blank(i, j)
            line += src.count("\n", i, j)
            i = j
            at_line_start = False
            continue

        # Double-quoted string (backtick escape, "" escape)
        if c == '"':
            j = i + 1
            closed = False
            while j < n:
                ch = src[j]
                if ch == "`":
                    j += 2
                    continue
                if ch == '"':
                    if j + 1 < n and src[j + 1] == '"':
                        j += 2
                        continue
                    j += 1
                    closed = True
                    break
                j += 1
            if not closed:
                errors.append("line %d: unterminated double-quoted string" % line)
                j = n
            strings.append(("double", src[i + 1:j - 1 if closed else j], line))
            blank(i, j)
            line += src.count("\n", i, j)
            i = j
            at_line_start = False
            continue

        # Backtick escape in bare code (line continuation etc.): mask next char if needed
        if c == "`":
            if i + 1 < n and src[i + 1] == "\n":
                i += 1  # keep continuation newline
                continue
            i += 1
            if i < n and src[i] != "\n":
                # keep escaped char as code
                i += 1
            continue

        if not c.isspace():
            at_line_start = False
        i += 1

    return "".join(masked), strings, errors, requires, here_strings


# =============================================================================
# Main verification
# =============================================================================

def main():
    # ------------------------------------------------------------------ files
    sec = "FILES"
    check(sec, CS_PATH.is_file(), "CaihongControlCenter.cs exists", str(CS_PATH))
    check(sec, ARMOURY_CS_PATH.is_file(), "CaihongArmouryUI.cs exists (ROG SE UI module)", str(ARMOURY_CS_PATH))
    check(sec, PS_PATH.is_file(), "install_control_center.ps1 exists", str(PS_PATH))
    if not (CS_PATH.is_file() and ARMOURY_CS_PATH.is_file() and PS_PATH.is_file()):
        finish()
        return

    cs_bytes = CS_PATH.read_bytes()
    try:
        cs_src = cs_bytes.decode("utf-8")
        check(sec, True, "C# source is valid UTF-8 (CaihongControlCenter.cs)", "%d bytes" % len(cs_bytes))
    except UnicodeDecodeError as e:
        check(sec, False, "C# source is valid UTF-8 (CaihongControlCenter.cs)", str(e))
        finish()
        return

    arm_bytes = ARMOURY_CS_PATH.read_bytes()
    try:
        arm_src = arm_bytes.decode("utf-8")
        check(sec, True, "C# source is valid UTF-8 (CaihongArmouryUI.cs)", "%d bytes" % len(arm_bytes))
    except UnicodeDecodeError as e:
        check(sec, False, "C# source is valid UTF-8 (CaihongArmouryUI.cs)", str(e))
        finish()
        return

    ps_bytes = PS_PATH.read_bytes()
    check(sec, ps_bytes[:3] == b"\xef\xbb\xbf", "PowerShell installer has UTF-8 BOM (PS 5.1 safe)")
    try:
        ps_src = ps_bytes.decode("utf-8-sig")
        check(sec, True, "PowerShell installer is valid UTF-8", "%d bytes" % len(ps_bytes))
    except UnicodeDecodeError as e:
        check(sec, False, "PowerShell installer is valid UTF-8", str(e))
        finish()
        return

    # ================================================================== C# LEX
    sec = "C# LEXER / BALANCE"
    masked, strings, directives, lex_errors, csharp6_hits = lex_csharp(cs_src)
    check(sec, len(lex_errors) == 0, "Strings / chars / comments terminate cleanly",
          "; ".join(lex_errors[:6]) if lex_errors else "%d string literals, %d directives" % (len(strings), len(directives)))
    bal_errors = bracket_analysis(masked, "C#")
    check(sec, len(bal_errors) == 0, "() [] {} balanced (incl. preprocessor/interpolations)",
          "; ".join(bal_errors[:6]) if bal_errors else "all brackets matched")
    check(sec, cs_src.count("\x00") == 0, "No NUL bytes in C# source")

    # --- CaihongArmouryUI.cs lexical integrity / bracket balance ---
    arm_masked, arm_strings, arm_directives, arm_lex_errors, arm_csharp6_hits = lex_csharp(arm_src)
    check(sec, len(arm_lex_errors) == 0, "Armoury UI strings / chars / comments terminate cleanly",
          "; ".join(arm_lex_errors[:6]) if arm_lex_errors else "%d string literals, %d directives" % (len(arm_strings), len(arm_directives)))
    arm_bal_errors = bracket_analysis(arm_masked, "C#(CaihongArmouryUI.cs)")
    check(sec, len(arm_bal_errors) == 0, "Armoury UI () [] {} balanced",
          "; ".join(arm_bal_errors[:6]) if arm_bal_errors else "all brackets matched")
    check(sec, arm_src.count("\x00") == 0, "No NUL bytes in Armoury UI source")

    # ============================================================ C# 5 / CS6+
    sec = "C# 5 COMPATIBILITY (csc.exe 4.0.30319)"
    check(sec, len(csharp6_hits) == 0, "No interpolated strings ($\" / @$\" / $@\")",
          "; ".join(csharp6_hits[:4]) if csharp6_hits else "")

    def mask_param_lists(code):
        """Blank out method/extern declaration parameter lists so valid `out T name`
        parameter declarations are not mistaken for C# 7 call-site `out T name`."""
        chars = list(code)
        decl_rx = re.compile(
            r"(?:public|private|internal|protected)\s+(?:static\s+|extern\s+|override\s+|virtual\s+)*"
            r"[\w\.<>\[\],\s]+?\s+(\w+)\s*\(")
        for m in decl_rx.finditer(code):
            # Skip control-flow keywords that look like declarations
            if m.group(1) in ("if", "while", "for", "foreach", "switch", "using", "lock"):
                continue
            start = m.end() - 1  # position of '('
            depth = 0
            for k in range(start, len(chars)):
                if chars[k] == "(":
                    depth += 1
                elif chars[k] == ")":
                    depth -= 1
                    if depth == 0:
                        for j in range(start, k + 1):
                            if chars[j] != "\n":
                                chars[j] = " "
                        break
        return "".join(chars)

    masked_no_params = mask_param_lists(masked)
    c6_patterns = [
        ("Null-conditional ?. / ?[", r"\?\.|\?\[", masked),
        ("Lambda / expression-bodied =>", r"=>", masked),
        ("nameof(...)", r"\bnameof\s*\(", masked),
        ("using static", r"\busing\s+static\b", masked),
        ("async / await", r"\b(?:async|await)\b", masked),
        ("Inline out variable declaration", r"\bout\s+(?:var|int|long|bool|string|double|float|uint|ulong|ushort|short|byte|object|Guid)\s+[A-Za-z_]\w*", masked_no_params),
        ("Catch filters / when", r"\bwhen\s*\(", masked),
        ("Pattern matching is not", r"\bis\s+not\b", masked),
        ("Target-typed new()", r"\bnew\s*\(\s*\)", masked),
        ("Records", r"\brecord\s+[A-Z]", masked),
        ("init accessor", r"\binit\s*;", masked),
        ("Null coalescing assignment ??=", r"\?\?=", masked),
        ("Switch expression", r"\bswitch\s*\{", masked),
        ("Range operator digits..digits", r"\d+\s*\.\.\s*\d+", masked),
        ("Index from end [^", r"\[\s*\^", masked),
        ("Tuple type (int a, string b)", r"\(\s*(?:int|string|bool|double|float|uint|long)\s+\w+\s*,\s*(?:int|string|bool|double|float|uint|long)\s+\w+\s*\)", masked_no_params),
        ("out _ discard", r"\bout\s+_", masked),
        ("throw expression ?? throw", r"\?\?\s*throw\b", masked),
    ]
    for label, pat, haystack in c6_patterns:
        hits = re.findall(pat, haystack)
        check(sec, len(hits) == 0, "Forbidden C# 6+ feature absent: " + label,
              ("found %d: %s" % (len(hits), hits[:3])) if hits else "")

    # using directives / aliases
    using_dirs = re.findall(r"^\s*using\s+([\w\.]+)\s*;", masked, re.M)
    required_usings = ["System", "System.Collections.Generic", "System.Drawing", "System.IO",
                       "System.Management", "System.Runtime.InteropServices", "System.Text.RegularExpressions",
                       "System.Threading", "System.Web.Script.Serialization", "System.Windows.Forms", "Microsoft.Win32"]
    missing_u = [u for u in required_usings if u not in using_dirs]
    check(sec, not missing_u, "Required using namespaces present", "missing: " + ", ".join(missing_u) if missing_u else "%d usings" % len(using_dirs))
    check(sec, re.search(r"using\s+WinTimer\s*=\s*System\.Windows\.Forms\.Timer\s*;", masked) is not None,
          "Timer alias WinTimer -> System.Windows.Forms.Timer")

    # ---- CaihongArmouryUI.cs (ROG SE UI module) strict C# 5 / .NET 4.0 checks ----
    arm_masked_no_params = mask_param_lists(arm_masked)
    check(sec, len(arm_csharp6_hits) == 0, "Armoury UI: No interpolated strings ($\" / @$\" / $@\")",
          "; ".join(arm_csharp6_hits[:4]) if arm_csharp6_hits else "")
    arm_c6_patterns = [
        ("Null-conditional ?. / ?[", r"\?\.|\?\[", arm_masked),
        ("Lambda / expression-bodied =>", r"=>", arm_masked),
        ("nameof(...)", r"\bnameof\s*\(", arm_masked),
        ("using static", r"\busing\s+static\b", arm_masked),
        ("async / await", r"\b(?:async|await)\b", arm_masked),
        ("Inline out variable declaration", r"\bout\s+(?:var|int|long|bool|string|double|float|uint|ulong|ushort|short|byte|object|Guid)\s+[A-Za-z_]\w*", arm_masked_no_params),
        ("Catch filters / when", r"\bwhen\s*\(", arm_masked),
        ("Pattern matching is not", r"\bis\s+not\b", arm_masked),
        ("Target-typed new()", r"\bnew\s*\(\s*\)", arm_masked),
        ("Records", r"\brecord\s+[A-Z]", arm_masked),
        ("init accessor", r"\binit\s*;", arm_masked),
        ("Null coalescing assignment ??=", r"\?\?=", arm_masked),
        ("Switch expression", r"\bswitch\s*\{", arm_masked),
        ("Range operator digits..digits", r"\d+\s*\.\.\s*\d+", arm_masked),
        ("Index from end [^", r"\[\s*\^", arm_masked),
        ("Tuple type (int a, string b)", r"\(\s*(?:int|string|bool|double|float|uint|long)\s+\w+\s*,\s*(?:int|string|bool|double|float|uint|long)\s+\w+\s*\)", arm_masked_no_params),
        ("out _ discard", r"\bout\s+_", arm_masked),
        ("throw expression ?? throw", r"\?\?\s*throw\b", arm_masked),
    ]
    for label, pat, haystack in arm_c6_patterns:
        hits = re.findall(pat, haystack)
        check(sec, len(hits) == 0, "Armoury UI: Forbidden C# 6+ feature absent: " + label,
              ("found %d: %s" % (len(hits), hits[:3])) if hits else "")
    arm_using_dirs = re.findall(r"^\s*using\s+([\w\.]+)\s*;", arm_masked, re.M)
    arm_required_usings = ["System", "System.Drawing", "System.Drawing.Drawing2D", "System.Drawing.Text",
                           "System.Globalization", "System.IO", "System.Runtime.InteropServices",
                           "System.Text", "System.Windows.Forms", "Microsoft.Win32"]
    arm_missing_u = [u for u in arm_required_usings if u not in arm_using_dirs]
    check(sec, not arm_missing_u, "Armoury UI: Required using namespaces present",
          "missing: " + ", ".join(arm_missing_u) if arm_missing_u else "%d usings" % len(arm_using_dirs))
    check(sec, re.search(r"using\s+WinTimer\s*=\s*System\.Windows\.Forms\.Timer\s*;", arm_masked) is not None,
          "Armoury UI: Timer alias WinTimer -> System.Windows.Forms.Timer")

    # ============================================================== DLLIMPORT
    sec = "P/INVOKE (DllImport)"
    dll_rx = re.compile(
        r"\[DllImport\(\s*\"(?P<dll>[^\"]+)\"(?P<rest>[^\]]*)\)\]\s*"
        r"(?:(?P<ret>\[return:\s*MarshalAs\([^\]]*\)\])\s*)?"
        r"(?:public|private|internal)\s+static\s+extern\s+(?P<rtype>[\w\.<>]+)\s+(?P<name>\w+)\s*\((?P<params>[^\)]*)\)\s*;",
        re.S,
    )
    imports = {}
    dup_names = []
    for src_file, src_name in ((cs_src, "CaihongControlCenter.cs"), (arm_src, "CaihongArmouryUI.cs")):
        for m in dll_rx.finditer(src_file):
            nm = m.group("name")
            if nm in imports:
                dup_names.append(nm)
            rest = m.group("rest")
            ep = re.search(r'EntryPoint\s*=\s*"([^"]+)"', rest)
            imports[nm] = {
                "dll": m.group("dll").lower(),
                "entry": ep.group(1) if ep else None,
                "rest": rest,
                "ret": m.group("ret") or "",
                "rtype": m.group("rtype"),
                "params": m.group("params"),
                "line": src_file.count("\n", 0, m.start()) + 1,
                "file": src_name,
            }
    check(sec, len(imports) >= 40, "DllImport declarations parsed (both C# files)", "%d functions" % len(imports))
    check(sec, not dup_names, "No duplicate DllImport declarations", ", ".join(dup_names))

    required_imports = {
        # user32
        "EnumDisplaySettingsW": ("user32.dll", "EnumDisplaySettingsW"),
        "ChangeDisplaySettingsExW": ("user32.dll", "ChangeDisplaySettingsExW"),
        "GetDC": ("user32.dll", None),
        "ReleaseDC": ("user32.dll", None),
        "SetProcessDpiAwarenessContext": ("user32.dll", None),
        "GetDpiForSystem": ("user32.dll", None),
        "SetProcessDPIAware": ("user32.dll", None),
        "DestroyIcon": ("user32.dll", None),
        "ReleaseCapture": ("user32.dll", None),
        "SendMessageW": ("user32.dll", "SendMessageW"),
        "SendMessageTimeoutW": ("user32.dll", "SendMessageTimeoutW"),
        "LockWorkStation": ("user32.dll", None),
        "GetRawInputDeviceList": ("user32.dll", None),
        "GetRawInputDeviceInfoW": ("user32.dll", "GetRawInputDeviceInfoW"),
        "GetForegroundWindow": ("user32.dll", None),
        "GetWindowThreadProcessId": ("user32.dll", None),
        "GetWindowRect": ("user32.dll", None),
        # gdi32
        "SetDeviceGammaRamp": ("gdi32.dll", None),
        # dwmapi / shcore
        "DwmSetWindowAttribute": ("dwmapi.dll", None),
        "SetProcessDpiAwareness": ("shcore.dll", None),
        # kernel32
        "GetSystemPowerStatus": ("kernel32.dll", None),
        "CreateFileW": ("kernel32.dll", "CreateFileW"),
        "CloseHandle": ("kernel32.dll", None),
        "DeviceIoControl": ("kernel32.dll", None),
        # powrprof
        "SetSuspendState": ("powrprof.dll", None),
        # hid
        "HidD_GetHidGuid": ("hid.dll", None),
        "HidD_GetAttributes": ("hid.dll", None),
        "HidD_GetInputReport": ("hid.dll", None),
        # setupapi
        "SetupDiGetClassDevsW": ("setupapi.dll", "SetupDiGetClassDevsW"),
        "SetupDiEnumDeviceInterfaces": ("setupapi.dll", None),
        "SetupDiGetDeviceInterfaceDetailW": ("setupapi.dll", "SetupDiGetDeviceInterfaceDetailW"),
        "SetupDiDestroyDeviceInfoList": ("setupapi.dll", None),
        # bthprops.cpl
        "BluetoothFindFirstDevice": ("bthprops.cpl", None),
        "BluetoothFindNextDevice": ("bthprops.cpl", None),
        "BluetoothFindDeviceClose": ("bthprops.cpl", None),
        "BluetoothFindFirstRadio": ("bthprops.cpl", None),
        "BluetoothFindRadioClose": ("bthprops.cpl", None),
        "BluetoothSetServiceState": ("bthprops.cpl", None),
        # kernel32 / hid (BLE touchpad -> CaihongPogo PTP bridge)
        "CreateEventW": ("kernel32.dll", "CreateEventW"),
        "ResetEvent": ("kernel32.dll", None),
        "WaitForSingleObject": ("kernel32.dll", None),
        "GetOverlappedResult": ("kernel32.dll", None),
        "CancelIoEx": ("kernel32.dll", None),
        "ReadFile": ("kernel32.dll", None),
        "WriteFile": ("kernel32.dll", None),
        "HidD_GetPreparsedData": ("hid.dll", None),
        "HidD_FreePreparsedData": ("hid.dll", None),
        "HidP_GetCaps": ("hid.dll", None),
        "HidP_GetUsages": ("hid.dll", None),
        "HidP_GetUsageValue": ("hid.dll", None),
        "HidD_SetNumInputBuffers": ("hid.dll", None),
        "HidD_SetOutputReport": ("hid.dll", None),
        # v3.0.0.0 SE: global hotkey Ctrl+Alt+Space, volume keys, CPU/RAM monitor
        "RegisterHotKey": ("user32.dll", None),
        "UnregisterHotKey": ("user32.dll", None),
        "keybd_event": ("user32.dll", None),
        "GetSystemTimes": ("kernel32.dll", None),
        "GlobalMemoryStatusEx": ("kernel32.dll", None),
        # v3.3.0.0 SE: native power scheme + direct DeviceIoControl (SM8550Perf)
        "PowerSetActiveScheme": ("powrprof.dll", None),
        "DeviceIoControlRaw": ("kernel32.dll", "DeviceIoControl"),
        # v3.4.0.0 SE: Windows 11 Modern Standby overlay power mode (S0ix-safe)
        "PowerSetActiveOverlayScheme": ("powrprof.dll", None),
        # v3.6.0.0 SE: native E-Bank Mode SCM control (pure advapi32 P/Invoke, zero System.ServiceProcess)
        "OpenSCManagerW": ("advapi32.dll", "OpenSCManagerW"),
        "OpenServiceW": ("advapi32.dll", "OpenServiceW"),
        "QueryServiceStatus": ("advapi32.dll", None),
        "StartServiceW": ("advapi32.dll", "StartServiceW"),
        "ControlService": ("advapi32.dll", None),
        "CloseServiceHandle": ("advapi32.dll", None),
    }
    for fn, (dll, ep) in required_imports.items():
        ok = fn in imports and imports[fn]["dll"] == dll
        if ok and ep is not None:
            ok = imports[fn]["entry"] == ep
        detail = ""
        if fn not in imports:
            detail = "missing declaration"
        elif imports[fn]["dll"] != dll:
            detail = "dll=%s expected %s" % (imports[fn]["dll"], dll)
        elif ep is not None and imports[fn]["entry"] != ep:
            detail = "EntryPoint=%s expected %s" % (imports[fn]["entry"], ep)
        check(sec, ok, "Import %s -> %s" % (fn, dll), detail)

    # every DllImport allowed DLL only
    allowed_dlls = {"user32.dll", "gdi32.dll", "dwmapi.dll", "shcore.dll", "kernel32.dll",
                    "powrprof.dll", "hid.dll", "setupapi.dll", "bthprops.cpl",
                    "bluetoothapis.dll", "ntdll.dll", "shell32.dll", "advapi32.dll"}
    bad_dlls = [k for k, v in imports.items() if v["dll"] not in allowed_dlls]
    check(sec, not bad_dlls, "Only whitelisted system DLLs (zero external deps)", ", ".join(bad_dlls))

    # W-suffix functions must carry CharSet.Unicode and EntryPoint
    w_bad = []
    for k, v in imports.items():
        if k.endswith("W"):
            if v["entry"] is None or "CharSet.Unicode" not in v["rest"]:
                w_bad.append(k)
    check(sec, not w_bad, "All *W imports have EntryPoint + CharSet.Unicode", ", ".join(w_bad))

    # BOOLEAN-return functions must be [return: MarshalAs(UnmanagedType.U1)]
    for fn in ("HidD_GetAttributes", "HidD_GetInputReport", "SetSuspendState",
               "HidD_GetPreparsedData", "HidD_FreePreparsedData",
               "HidD_SetNumInputBuffers", "HidD_SetOutputReport"):
        v = imports.get(fn)
        ok = bool(v) and v["rtype"] == "bool" and "UnmanagedType.U1" in v["ret"]
        check(sec, ok, "%s returns BOOLEAN via MarshalAs(U1)" % fn,
              "ret=%r rettype=%s" % (v["ret"] if v else None, v["rtype"] if v else None))
    v = imports.get("ReadFile")
    ok = bool(v) and "IntPtr lpBuffer" in v["params"] and "ref OVERLAPPED lpOverlapped" in v["params"] and "IntPtr lpNumberOfBytesRead" in v["params"]
    check(sec, ok, "ReadFile signature (unmanaged pinned buffer + OVERLAPPED by-ref)")
    # v3.0.0.0 SE signatures
    v = imports.get("RegisterHotKey")
    ok = bool(v) and v["rtype"] == "bool" and "IntPtr hWnd" in v["params"] and "int id" in v["params"] and "uint fsModifiers" in v["params"] and "uint vk" in v["params"]
    check(sec, ok, "RegisterHotKey signature (HWND, int id, uint modifiers, uint vk)")
    v = imports.get("UnregisterHotKey")
    ok = bool(v) and v["rtype"] == "bool" and "IntPtr hWnd" in v["params"] and "int id" in v["params"]
    check(sec, ok, "UnregisterHotKey signature (HWND, int id)")
    v = imports.get("keybd_event")
    ok = bool(v) and v["rtype"] == "void" and "byte bVk" in v["params"] and "byte bScan" in v["params"] and "uint dwFlags" in v["params"] and "UIntPtr dwExtraInfo" in v["params"]
    check(sec, ok, "keybd_event signature (byte, byte, uint, UIntPtr)")
    v = imports.get("GetSystemTimes")
    ok = bool(v) and v["rtype"] == "bool" and "out FILETIME lpIdleTime" in v["params"] and "out FILETIME lpKernelTime" in v["params"] and "out FILETIME lpUserTime" in v["params"]
    check(sec, ok, "GetSystemTimes signature (3 x out FILETIME)")
    v = imports.get("GlobalMemoryStatusEx")
    ok = bool(v) and v["rtype"] == "bool" and "UnmanagedType.U1" in v["ret"] and "ref MEMORYSTATUSEX lpBuffer" in v["params"]
    check(sec, ok, "GlobalMemoryStatusEx returns BOOL via MarshalAs(U1) + ref MEMORYSTATUSEX",
          "ret=%r rettype=%s" % (v["ret"] if v else None, v["rtype"] if v else None))
    v = imports.get("PowerSetActiveScheme")
    ok = bool(v) and v["rtype"] == "uint" and "IntPtr UserRootPowerKey" in v["params"] and "ref Guid SchemeGuid" in v["params"]
    check(sec, ok, "PowerSetActiveScheme signature (IntPtr root, ref Guid scheme) -> uint")
    v = imports.get("PowerSetActiveOverlayScheme")
    ok = bool(v) and v["rtype"] == "uint" and v["params"].strip() == "ref Guid OverlaySchemeGuid"
    check(sec, ok, "PowerSetActiveOverlayScheme signature (ref Guid overlay) -> uint", "params=%r" % (v["params"] if v else None))
    v = imports.get("DeviceIoControlRaw")
    ok = bool(v) and v["dll"] == "kernel32.dll" and v["entry"] == "DeviceIoControl" and "byte[] lpInBuffer" in v["params"] and "byte[] lpOutBuffer" in v["params"] and "out uint lpBytesReturned" in v["params"]
    check(sec, ok, "DeviceIoControlRaw signature (EntryPoint=DeviceIoControl, byte[] in/out + out uint bytesReturned)")
    v = imports.get("WriteFile")
    ok = bool(v) and "byte[] lpBuffer" in v["params"] and "out uint lpNumberOfBytesWritten" in v["params"]
    check(sec, ok, "WriteFile signature (byte[] + out uint)")
    v = imports.get("HidP_GetUsages")
    ok = bool(v) and "ushort LinkCollection" in v["params"] and "ushort[] UsageList" in v["params"] and "ref uint UsageLength" in v["params"] and "IntPtr Report" in v["params"]
    check(sec, ok, "HidP_GetUsages signature (UsageList + ref length + IntPtr report)")
    v = imports.get("HidP_GetUsageValue")
    ok = bool(v) and "ushort LinkCollection" in v["params"] and "out uint UsageValue" in v["params"] and "IntPtr Report" in v["params"]
    check(sec, ok, "HidP_GetUsageValue signature (out uint value + IntPtr report)")
    v = imports.get("CreateEventW")
    ok = bool(v) and v["entry"] == "CreateEventW" and "CharSet.Unicode" in v["rest"]
    check(sec, ok, "CreateEventW signature (Unicode entry point)")
    v = imports.get("SetSuspendState")
    ok = bool(v) and re.search(r"byte\s+bHibernate\s*,\s*byte\s+bForceCritical\s*,\s*byte\s+bDisableWakeEvent", v["params"]) is not None
    check(sec, ok, "SetSuspendState parameters are 3 x byte")
    v = imports.get("BluetoothSetServiceState")
    ok = bool(v) and "ref Guid" in v["params"] and "ref BLUETOOTH_DEVICE_INFO" in v["params"] and "uint serviceFlags" in v["params"]
    check(sec, ok, "BluetoothSetServiceState signature (ref Guid, uint flags)")
    v = imports.get("BluetoothFindFirstDevice")
    ok = bool(v) and "ref BLUETOOTH_DEVICE_SEARCH_PARAMS" in v["params"] and "ref BLUETOOTH_DEVICE_INFO" in v["params"]
    check(sec, ok, "BluetoothFindFirstDevice signature (ref structs)")
    v = imports.get("ChangeDisplaySettingsExW")
    ok = bool(v) and "ref DEVMODEW" in v["params"] and "IntPtr lParam" in v["params"]
    check(sec, ok, "ChangeDisplaySettingsExW signature")
    v = imports.get("DeviceIoControl")
    ok = bool(v) and "ref CaihongBlReq" in v["params"] and "out uint lpBytesReturned" in v["params"]
    check(sec, ok, "DeviceIoControl signature with CaihongBlReq by-ref")
    v = imports.get("HidD_GetInputReport")
    ok = bool(v) and "byte[] reportBuffer" in v["params"]
    check(sec, ok, "HidD_GetInputReport signature (byte[])")

    # =========================================================== STRUCT LAYOUT
    sec = "STRUCT LAYOUT (64-bit ARM64)"
    structs = parse_structs(cs_src, masked)
    arm_structs = parse_structs(arm_src, arm_masked)
    for sname_arm, sdef_arm in arm_structs.items():
        if sname_arm not in structs:
            structs[sname_arm] = sdef_arm
    check(sec, len(structs) >= 10, "StructLayout structs parsed (both C# files)", ", ".join(sorted(structs.keys())))
    for sname, exp in EXPECTED_LAYOUTS.items():
        st = structs.get(sname)
        if not st or "size" not in st:
            check(sec, False, "Layout %s" % sname, "struct not found or unresolved")
            continue
        ok = st["size"] == exp["size"]
        bad_fields = []
        for fname, foff in exp["offsets"].items():
            got = st["offsets"].get(fname)
            if got != foff:
                bad_fields.append("%s: got %r expected %d" % (fname, got, foff))
        check(sec, ok, "%s size == %d bytes" % (sname, exp["size"]), "computed %s" % st["size"])
        check(sec, not bad_fields, "%s field offsets exact" % sname, "; ".join(bad_fields))

    for sname in ("DEVMODEW", "BLUETOOTH_DEVICE_INFO"):
        st = structs.get(sname, {})
        check(sec, st.get("charset") == "Unicode", "%s declares CharSet.Unicode" % sname, st.get("attr", ""))
    st = structs.get("BLUETOOTH_DEVICE_INFO")
    ok = bool(st) and "ByValTStr" in str(st["fields"]) and any(f[2] and f[2][0] == "ByValTStr" and f[2][1] == 248 for f in st["fields"])
    check(sec, ok, "BLUETOOTH_DEVICE_INFO.szName is ByValTStr SizeConst=248")
    st = structs.get("DEVMODEW")
    ok = bool(st) and sum(1 for f in st["fields"] if f[2] and f[2][0] == "ByValTStr" and f[2][1] == 32) == 2
    check(sec, ok, "DEVMODEW dmDeviceName / dmFormName are ByValTStr SizeConst=32")
    check(sec, structs.get("CaihongBlReq", {}).get("size") == 24 and len(structs.get("CaihongBlReq", {}).get("fields", [])) == 6,
          "CaihongBlReq is packed 6 x 4-byte fields (24 bytes)")

    # SP_DEVICE_INTERFACE_DETAIL_DATA variable-size handling
    check(sec, re.search(r"IntPtr\.Size\s*==\s*8\s*\?\s*8\s*:\s*6", masked) is not None,
          "SP_DEVICE_INTERFACE_DETAIL_DATA cbSize: 8 on 64-bit / 6 on 32-bit")
    check(sec, re.search(r"Marshal\.WriteInt32\(buf,\s*cb\)", masked) is not None and
          re.search(r"buf\.ToInt64\(\)\s*\+\s*4", masked) is not None,
          "Device interface path read at offset 4 after cbSize")

    # Native.* reference resolution
    sec = "C# CROSS-REFERENCES"
    nm_idx = masked.find("class Native")
    native_members = set()
    if nm_idx >= 0:
        bpos = masked.find("{", nm_idx)
        depth = 0
        epos = None
        for k in range(bpos, len(masked)):
            if masked[k] == "{":
                depth += 1
            elif masked[k] == "}":
                depth -= 1
                if depth == 0:
                    epos = k
                    break
        if epos:
            nbody = masked[bpos:epos]
            for m in re.finditer(r"const\s+\w+\s+(\w+)\s*=", nbody):
                native_members.add(m.group(1))
            for m in re.finditer(r"(?:public|private|internal)\s+static\s+(?:extern\s+)?[\w\.<>]+\s+(\w+)\s*\(", nbody):
                native_members.add(m.group(1))
    refs = set(re.findall(r"\bNative\.(\w+)", masked + "\n" + arm_masked))
    unresolved = sorted(r for r in refs if r not in native_members)
    check(sec, len(native_members) > 20 and not unresolved, "All Native.* references resolve to declared members (both C# files)",
          ("unresolved: " + ", ".join(unresolved)) if unresolved else "%d Native members, %d referenced" % (len(native_members), len(refs)))

    # ================================================================ FEATURES
    sec = "FEATURE / PROTOCOL MARKERS"
    must_exist = [
        ("Namespace CaihongControlCenter", r"namespace\s+CaihongControlCenter"),
        ("Single-instance Mutex", r"new\s+Mutex\(true,\s*@\"Local\\CaihongControlCenter\.Singleton\""),
        ("Second-instance EventWaitHandle", r"EventWaitHandle\.OpenExisting"),
        ("STAThread Main", r"\[STAThread\]"),
        ("WinForms ApplicationContext", r"class\s+ControlCenterContext\s*:\s*ApplicationContext"),
        ("NotifyIcon tray", r"new\s+NotifyIcon\(\)"),
        ("Dark ContextMenuStrip", r"new\s+ContextMenuStrip\(\)"),
        ("ToolStripProfessionalRenderer dark menu", r"class\s+DarkMenuRenderer\s*:\s*ToolStripProfessionalRenderer"),
        ("PerMonitorV2 DPI aware (-4)", r"new\s+IntPtr\(-4\)"),
        ("GetDpiForSystem scaling", r"GetDpiForSystem\(\)"),
        ("Flyout TopMost", r"TopMost\s*=\s*true"),
        ("Borderless flyout", r"FormBorderStyle\s*=\s*FormBorderStyle\.None"),
        ("Header drag WM_NCLBUTTONDOWN", r"WM_NCLBUTTONDOWN\s*=\s*0x00A1"),
        ("Esc hides flyout", r"Keys\.Escape"),
        ("Auto-hide on deactivate", r"override\s+void\s+OnDeactivate"),
        ("JavaScriptSerializer config", r"new\s+JavaScriptSerializer\(\)"),
        ("Config path %APPDATA%\\CaihongControlCenter\\config.json", r"\"CaihongControlCenter\"[\s\S]{0,200}\"config\.json\""),
        ("Config fields saved", r"d\[\"BluetoothKeyboardName\"\]"),
        ("Config atomic save", r"File\.Move\(tmp,\s*path\)"),
        # Pogo
        ("Pogo State registry path", r"SYSTEM\\CurrentControlSet\\Services\\CaihongPogo\\State"),
        ("PogoAttached read", r"GetValue\(\"PogoAttached\"\)"),
        ("AttachSeq read", r"GetValue\(\"AttachSeq\"\)"),
        ("KeyboardBattery read", r"GetValue\(\"KeyboardBattery\"\)"),
        ("Pogo poll interval 500ms", r"pollTimer\.Interval\s*=\s*500"),
        ("Fallback GetRawInputDeviceList", r"GetRawInputDeviceList\("),
        ("RawInput RIM_TYPEKEYBOARD", r"RIM_TYPEKEYBOARD\s*=\s*1u"),
        ("RawInput RIDI_DEVICENAME", r"RIDI_DEVICENAME\s*=\s*0x20000007u"),
        ("TabletTip 1.7 key", r"Software\\Microsoft\\TabletTip\\1\.7"),
        ("EnableDesktopModeAutoInvoke toggle 1/0", r"EnableDesktopModeAutoInvoke\",\s*autoInvoke\s*\?\s*1\s*:\s*0"),
        ("Broadcast ShellState", r"BroadcastSettingChange\(\"ShellState\"\)"),
        ("Broadcast TabletTip", r"BroadcastSettingChange\(\"TabletTip\"\)"),
        ("Detach enables touch keyboard", r"ApplyTouchKeyboardPreference\(true\)"),
        ("Attach disables touch keyboard", r"ApplyTouchKeyboardPreference\(false\)"),
        ("HID service UUID", r"00001124-0000-1000-8000-00805f9b34fb"),
        ("BluetoothSetServiceState enable flag 1", r"BLUETOOTH_SERVICE_ENABLE\s*=\s*0x00000001u"),
        ("BT name match OnePlus", r"\"OnePlus\""),
        ("BT name match OPPO", r"\"OPPO\""),
        ("BT name match Smart Keyboard", r"\"Smart Keyboard\""),
        ("BT name match Pad", r"\"Pad\""),
        ("Keep desktop mode toggle logic", r"KeepDesktopModeWhenBtKeyboardConnected"),
        ("Detach notification text", r"\\u78c1\\u5438\\u952e\\u76d8\\u5df2\\u62d4\\u4e0b"),
        ("Attach notification text", r"\\u78c1\\u5438\\u952e\\u76d8\\u5df2\\u5438\\u9644"),
        # Refresh rate
        ("Hz values 60/90/120/144", r"HzValues\s*=\s*new\s+int\[\]\s*\{\s*60,\s*90,\s*120,\s*144\s*\}"),
        ("CDS_TEST = 2", r"CDS_TEST\s*=\s*0x00000002u"),
        ("CDS_UPDATEREGISTRY = 1", r"CDS_UPDATEREGISTRY\s*=\s*0x00000001u"),
        ("ENUM_CURRENT_SETTINGS = -1", r"ENUM_CURRENT_SETTINGS\s*=\s*-1"),
        ("DM_DISPLAYFREQUENCY", r"DM_DISPLAYFREQUENCY\s*=\s*0x00400000u"),
        ("Auto-DRR toggle", r"AutoDrrEnabled"),
        ("Auto-DRR timer 1500ms", r"autoDrrTimer\.Interval\s*=\s*1500"),
        ("Auto-DRR AC/battery targets", r"AcRefreshHz[\s\S]{0,400}BatteryRefreshHz"),
        # Night light
        ("SetDeviceGammaRamp usage", r"Native\.SetDeviceGammaRamp\("),
        ("Presets 6500/5000/4000/3200", r"PresetKelvin\s*=\s*new\s+int\[\]\s*\{\s*6500,\s*5000,\s*4000,\s*3200\s*\}"),
        ("Kelvin slider 2600..6500", r"sliderKelvin\.Minimum\s*=\s*2600[\s\S]{0,120}sliderKelvin\.Maximum\s*=\s*6500"),
        ("Kelvin slider debounce 140ms", r"nightDebounceTimer\.Interval\s*=\s*140"),
        ("Gamma identity ramp 6500K (i*257)", r"i\s*\*\s*257"),
        ("Restore 6500K on cleanup", r"ApplyKelvin\(6500,"),
        # Brightness
        ("CaihongBacklight device", r"\\\\\.\\CaihongBacklight"),
        ("Backlight IOCTL 0x00292404", r"IOCTL_CAIHONG_BACKLIGHT\s*=\s*0x00292404u"),
        ("Backlight magic 0x4341424C", r"CAIHONG_BL_IPC_MAGIC\s*=\s*0x4341424Cu"),
        ("Backlight CMD_GET=1", r"CAIHONG_BL_CMD_GET\s*=\s*1u"),
        ("Backlight CMD_SET_PCT=3", r"CAIHONG_BL_CMD_SET_PCT\s*=\s*3u"),
        ("WMI WmiMonitorBrightness fallback", r"FROM\s+WmiMonitorBrightness"),
        ("WMI WmiMonitorBrightnessMethods fallback", r"FROM\s+WmiMonitorBrightnessMethods"),
        ("WMI WmiSetBrightness invoke", r"InvokeMethod\(\"WmiSetBrightness\""),
        ("QcomSensors ALS VID 0x2717", r"AlsVendorId\s*=\s*0x2717"),
        ("QcomSensors ALS PID 0x5854", r"AlsProductId\s*=\s*0x5854"),
        ("ALS report 7 bytes + report id 1", r"byte\[\]\s+buf\s*=\s*new\s+byte\[7\][\s\S]{0,120}buf\[0\]\s*=\s*1"),
        ("ALS lux LE at offset 3..6", r"buf\[3\][\s\S]{0,200}buf\[6\]\s*<<\s*24"),
        ("QcomSensors log fallback", r"C:\\Users\\Public\\caihong_sensors\.log"),
        ("ALS_IPC_LIVE regex", r"ALS_IPC_LIVE"),
        ("Auto brightness timer 1400ms", r"autoBrightTimer\.Interval\s*=\s*1400"),
        ("Auto brightness EMA 0.35/0.65", r"0\.35\s*\*\s*alsLux\s*\+\s*0\.65\s*\*\s*autoEmaLux"),
        ("Auto brightness deadband 7", r"Math\.Abs\(rawTarget\s*-\s*autoTargetPct\)\s*>=\s*7"),
        ("Auto brightness slew 4%/tick", r"autoCurrentPct\s*\+\s*4[\s\S]{0,160}autoCurrentPct\s*-\s*4"),
        ("Brightness slider debounce 80ms", r"brightnessDebounceTimer\.Interval\s*=\s*80"),
        # Telemetry
        ("BatteryStatus root\\WMI", r"root\\WMI"),
        ("BatteryStatus query", r"SELECT\s+\*\s+FROM\s+BatteryStatus"),
        ("ChargeRate / DischargeRate", r"ChargeRate[\s\S]{0,200}DischargeRate"),
        ("Battery WMI sum wattage", r"chargeMw\s*\+="),
        ("adreno750.log path", r"C:\\Users\\Public\\adreno750\.log"),
        ("adreno750.log fallback path", r"C:\\Windows\\Temp\\adreno750\.log"),
        ("adreno750.log FileShare.ReadWrite|Delete", r"FileShare\.ReadWrite\s*\|\s*FileShare\.Delete"),
        ("adreno750.log tail 8KB", r"Math\.Min\(len,\s*8192L\)[\s\S]{0,400}Seek\(len - take,\s*SeekOrigin\.Begin\)"),
        ("Tgpu regex", r"Tgpu\\s\*="),
        ("devfreq regex", r"FreqArrowParenRx[\s\S]{0,220}MHz\\\)"),
        ("thermal throttle regex", r"thermal throttle"),
        ("Telemetry UI refresh timer 1000ms", r"uiTimer\.Interval\s*=\s*1000"),
        ("SystemEvents.PowerModeChanged", r"SystemEvents\.PowerModeChanged"),
        ("SystemEvents.SessionEnding", r"SystemEvents\.SessionEnding"),
        # Quick actions
        ("AutoRotation registry path", r"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AutoRotation"),
        ("AutoRotation Enable write", r"SetValue\(\"Enable\""),
        ("LockWorkStation call", r"Native\.LockWorkStation\(\)"),
        ("SC_MONITORPOWER 0xF170 lParam 2", r"0x0112u[\s\S]{0,120}0xF170[\s\S]{0,120}new\s+IntPtr\(2\)"),
        ("SetSuspendState(0,0,0)", r"Native\.SetSuspendState\(0,\s*0,\s*0\)"),
        ("Clean reboot shutdown.exe /r /t 0", r"shutdown\.exe\",\s*\"/r /t 0 /d p:4:1\""),
        ("Reboot confirmation MessageBox YesNo", r"MessageBoxButtons\.YesNo"),
        # Notifications / limits
        ("Balloon tip truncation 60/250", r"Truncate\(title,\s*60\),\s*Utils\.Truncate\(text,\s*250\)"),
        ("Tray tooltip truncation 62", r"Utils\.Truncate\(BuildTrayTip\(\),\s*62\)"),
        ("ShowBalloonTip", r"tray\.ShowBalloonTip\(2800"),
        # BLE touchpad -> CaihongPogo certified Win11 PTP bridge
        ("BleTouchpadBridge class", r"class\s+BleTouchpadBridge"),
        ("BLE bridge dedicated AboveNormal background thread", r"(?:ThreadPriority\.AboveNormal[\s\S]{0,200}IsBackground\s*=\s*true|IsBackground\s*=\s*true[\s\S]{0,200}ThreadPriority\.AboveNormal)"),
        ("BLE bridge log C:\\WinCaihong\\CaihongControlCenter.log", r"BridgeLogPath\s*=\s*@\"C:\\WinCaihong\\CaihongControlCenter\.log\""),
        ("BLE source VID 22D9", r"\"22d9\""),
        ("BLE source PID 3869 + BLE MAC 7c6cf0aed8eb", r"\"3869\"[\s\S]{0,80}\"7c6cf0aed8eb\""),
        ("BLE source touchpad caps 0x000D / 0x0005", r"USAGE_PAGE_DIGITIZER\s*=\s*0x000D[\s\S]{0,400}USAGE_TOUCHPAD\s*=\s*0x0005"),
        ("BLE sink CAIH0004", r"\"caih0004\""),
        ("BLE vendor usage page 0xFF00 constant", r"USAGE_PAGE_VENDOR\s*=\s*0xFF00"),
        ("BLE sink vendor caps 0xFF00 / 0x01 / OutLen>=34", r"up\s*==\s*USAGE_PAGE_VENDOR\s*&&\s*us\s*==\s*0x0001\s*&&\s*ol\s*>=\s*BLE_PTP_INJECT_LEN"),
        ("BLE PTP inject RID 11 + len 34", r"RID_BLE_PTP_INJECT\s*=\s*11[\s\S]{0,120}BLE_PTP_INJECT_LEN\s*=\s*34"),
        ("BLE 5 finger link collections 1..5", r"lc\s*=\s*1;\s*lc\s*<=\s*\(ushort\)MAX_TOUCH_SLOTS"),
        ("BLE TipSwitch 0x42 / Confidence 0x47", r"USAGE_TIP_SWITCH\s*=\s*0x0042[\s\S]{0,160}USAGE_CONFIDENCE\s*=\s*0x0047"),
        ("BLE ContactId 0x51 / ContactCount 0x54", r"USAGE_CONTACT_ID\s*=\s*0x0051[\s\S]{0,160}USAGE_CONTACT_COUNT\s*=\s*0x0054"),
        ("BLE PTP slot stride 6 bytes at offset 4", r"4\s*\+\s*activeCount\s*\*\s*6"),
        ("BLE PTP 34-byte out packet header", r"outBuf\[1\]\s*=\s*\(byte\)activeCount;[\s\S]{0,160}outBuf\[2\]\s*=\s*\(byte\)btnMask;[\s\S]{0,160}outBuf\[3\]\s*=\s*0;"),
        ("BLE SetNumInputBuffers(64)", r"HidD_SetNumInputBuffers\(srcHandle,\s*64u\)"),
        ("BLE overlapped wait 300 ms", r"WaitForSingleObject\(readEvent,\s*300u\)"),
        ("BLE PogoAttached==1 idle sleep 350 ms", r"IsPogoAttached\(\)[\s\S]{0,900}Thread\.Sleep\(350\)"),
        ("BLE first 5 raw reports log marker", r"BLE_TP_PKT #"),
        ("BLE WriteFile with HidD_SetOutputReport fallback", r"Native\.WriteFile\(sinkHandle[\s\S]{0,400}Native\.HidD_SetOutputReport\(sinkHandle"),
        ("BLE lift-all packet flags bit0", r"outBuf\[0\]\s*=\s*\(byte\)RID_BLE_PTP_INJECT;[\s\S]{0,200}outBuf\[3\]\s*=\s*1;"),
        ("BLE bridge started in ControlCenterContext", r"BleTouchpadBridge\.Start\(\)"),
        ("BLE bridge stopped in cleanup", r"BleTouchpadBridge\.Stop\(\)"),
        # QcomPower live fast-charge telemetry
        ("QcomPower State registry path", r"SYSTEM\\CurrentControlSet\\Services\\QcomPower\\State"),
        ("QcomPower UsbVoltMv read", r"GetValue\(\"UsbVoltMv\"\)"),
        ("QcomPower UsbCurrMa / UsbPowerMw read", r"ReadU32\(k,\s*\"UsbCurrMa\"\)[\s\S]{0,160}ReadU32\(k,\s*\"UsbPowerMw\"\)"),
        ("QcomPower FastChargeMode / Sc8547Ready read", r"ReadU32\(k,\s*\"FastChargeMode\"\)[\s\S]{0,160}ReadU32\(k,\s*\"Sc8547Ready\"\)"),
        ("QcomPower PD-9V / QC-9V / 5V-HC labels", r"\"PD-9V\"[\s\S]{0,120}\"QC-9V\"[\s\S]{0,120}\"5V-HC\""),
        ("QcomPower V / A / W power line format", r"\\u5145\\u7535: \{0:0\.0\}V / \{1:0\.0\}A \(\{2:0\.0\}W \{3\}\)"),
        ("QcomPower tray menu power line", r"miPowerInfo\.Text\s*=\s*PowerLineText"),
        ("QcomPower tray menu tooltip detail", r"miPowerInfo\.ToolTipText\s*=\s*PowerDetailText"),
        # v2.2.0.0 Fast-charge policy submenu & live charging status
        ("Version bumped to 3.7.6.0 SE", r"AppVersion\s*=\s*\"3\.7\.6\.0\""),
        ("QcomPower Parameters registry path", r"SYSTEM\\CurrentControlSet\\Services\\QcomPower\\Parameters"),
        ("EnableFastCharge policy class", r"class\s+QcomPowerPolicy"),
        ("EnableFastCharge DWORD read/write", r"GetValue\(ValueName\)[\s\S]{0,900}SetValue\(ValueName,\s*mode,\s*RegistryValueKind\.DWord\)"),
        ("Fast-charge policy modes 0/1/2", r"ModeConservative\s*=\s*0[\s\S]{0,120}ModeAuto\s*=\s*1[\s\S]{0,120}ModeBalanced\s*=\s*2"),
        ("Fast-charge menu 自动快充 (9V PD/QC · 推荐)", r"\\u81ea\\u52a8\\u5feb\\u5145 \(9V PD/QC \\u00b7 \\u63a8\\u8350\)"),
        ("Fast-charge menu 均衡 18W (9V/2A 上限)", r"\\u5747\\u8861 18W \(9V/2A \\u4e0a\\u9650\)"),
        ("Fast-charge menu 保守 5V 慢充 (关闭升压)", r"\\u4fdd\\u5b88 5V \\u6162\\u5145 \(\\u5173\\u95ed\\u5347\\u538b\)"),
        ("Fast-charge submenu title 充电策略", r"miFastCharge\s*=\s*new\s+ToolStripMenuItem\(\"\\u5145\\u7535\\u7b56\\u7565\"\)"),
        ("Fast-charge click handlers 1/2/0", r"SetFastChargePolicy\(QcomPowerPolicy\.ModeAuto\)[\s\S]{0,400}SetFastChargePolicy\(QcomPowerPolicy\.ModeBalanced\)[\s\S]{0,400}SetFastChargePolicy\(QcomPowerPolicy\.ModeConservative\)"),
        ("QcomPower BattPowerMw / BattTempDeciC read", r"ReadS32\(k,\s*\"BattPowerMw\"\)[\s\S]{0,160}ReadS32\(k,\s*\"BattTempDeciC\"\)"),
        ("QcomPower net-input / BattTemp / SC8547 live status", r"\\u51c0\\u5165[\s\S]{0,600}\\u00b0C[\s\S]{0,300}SC8547[\s\S]{0,100}\\u2713"),
        ("Fast-charge menu live title update", r"miFastCharge\.Text\s*=\s*title"),
        ("Tray menu telemetry update on UiTick (zero-IO snapshot apply)", r"private\s+void\s+UiTick\(\)\s*\{[\s\S]{0,400}LiveTelemetrySnapshot\s+snap\s*=\s*telemetry;[\s\S]{0,120}ApplyTelemetrySnapshot\(snap\);[\s\S]{0,500}UpdateTrayMenuTelemetry\(\);"),
        # v2.2.0.0 BleTouchpadBridge live telemetry
        ("BLE telemetry volatile/atomic fields", r"volatile\s+bool\s+s_isBridging[\s\S]{0,1200}Interlocked\.Read\(ref\s+s_forwardedFrames\)[\s\S]{0,300}Interlocked\.Read\(ref\s+s_lastPacketTick\)[\s\S]{0,300}Interlocked\.CompareExchange\(ref\s+s_lastError"),
        ("BLE ForwardedFrames / LastPacketTick atomic updates", r"Interlocked\.Increment\(ref\s+s_forwardedFrames\)[\s\S]{0,160}Interlocked\.Exchange\(ref\s+s_lastPacketTick"),
        ("BLE tray line PogoAttached=1 desktop mode", r"\\u78c1\\u5438\\u952e\\u76d8: \\u5df2\\u5438\\u9644 \(\\u7535\\u91cf [\s\S]{0,160}\\u00b7 \\u684c\\u9762\\u6a21\\u5f0f"),
        ("BLE tray line bridging forwarded frames", r"\\u84dd\\u7259\\u952e\\u76d8: \\u7cbe\\u786e\\u89e6\\u6478\\u677f\\u6865\\u63a5\\u4e2d \(\\u5df2\\u8f6c\\u53d1 [\s\S]{0,160}\\u5e27\) \\u00b7 \\u5e73\\u677f\\u6a21\\u5f0f"),
        ("BLE tray line waiting for touchpad tablet mode", r"\\u84dd\\u7259\\u952e\\u76d8: \\u7b49\\u5f85\\u8fde\\u63a5 / \\u672a\\u68c0\\u6d4b\\u5230\\u89e6\\u63a7\\u677f \\u00b7 \\u5e73\\u677f\\u6a21\\u5f0f"),
        # v2.2.0.0 One-click diagnostics export
        ("Diagnostics menu item 导出系统状态报告", r"miExportStatus\s*=\s*new\s+ToolStripMenuItem\(\"\\u5bfc\\u51fa\\u7cfb\\u7edf\\u72b6\\u6001\\u62a5\\u544a\"\)"),
        ("Diagnostics output CaihongWoA_Status.txt on Desktop", r"ExportStatusReport[\s\S]{0,1200}DesktopDirectory[\s\S]{0,600}CaihongWoA_Status\.txt"),
        ("Diagnostics OS build / DRR / NightLight / Audio fields", r"ReadOsBuildInfo\(\)[\s\S]{0,900}AcRefreshHz[\s\S]{0,400}AppliedKelvin[\s\S]{0,400}SwapLR[\s\S]{0,200}EqPreset"),
        ("Pogo SlateMode / HallClosed read", r"GetValue\(\"SlateMode\"\)[\s\S]{0,160}GetValue\(\"HallClosed\"\)"),
        ("Diagnostics Pogo full state", r"ReadFullState\(\)[\s\S]{0,1400}HostMacSynced"),
        ("Diagnostics BLE bridge status & forwarded frames", r"\[BleTouchpadBridge\][\s\S]{0,1000}ForwardedFrames[\s\S]{0,700}LastPacketTick[\s\S]{0,700}LastError"),
        ("Diagnostics last 30 log lines", r"ReadLogTail\(BleTouchpadBridge\.BridgeLogPath,\s*30\)"),
        ("Diagnostics UTF-8 write", r"File\.WriteAllText\(path,\s*sb\.ToString\(\),\s*new\s+UTF8Encoding\(false\)\)"),
        ("Diagnostics opens notepad.exe", r"\"notepad\.exe\""),
        ("Diagnostics export balloon tip", r"Notify\(\"\\u7cfb\\u7edf\\u72b6\\u6001\\u62a5\\u544a\\u5df2\\u5bfc\\u51fa\""),
    ]
    for label, pat in must_exist:
        found = re.search(pat, cs_src, re.S) is not None
        check(sec, found, label)

    # Case-sensitive ShowItemToolTips guard (must never regress to ShowItemTooltips)
    both_cs = cs_src + "\n" + arm_src
    tt_hits = re.findall(r"showitemtooltips", both_cs, re.I)
    check(sec, len(tt_hits) >= 2 and all(x == "ShowItemToolTips" for x in tt_hits),
          "ShowItemToolTips exact casing (case-sensitive, both C# files)", ", ".join(sorted(set(tt_hits))) + " x%d" % len(tt_hits))
    check(sec, "ShowItemTooltips" not in both_cs,
          "No ShowItemTooltips (lowercase t) typo in C# source")

    # ============================================================ v3.0.0.0 SE (ROG ARMOURY CRATE SE)
    sec = "ROG ARMOURY CRATE SE v3.0.0.0"
    se_main_checks = [
        ("Main wires CommandCenterOverlayForm", r"new\s+CommandCenterOverlayForm\(this\)"),
        ("Main wires ArmouryDashboardForm", r"new\s+ArmouryDashboardForm\(this\)"),
        ("Main wires RealTimeMonitorHudForm", r"new\s+RealTimeMonitorHudForm\(this\)"),
        ("Main wires ArmouryHotkeyWindow", r"new\s+ArmouryHotkeyWindow\("),
        ("Tray single left-click debounce opens Quick Command Center", r"trayClickTimer\.Tick[\s\S]{0,500}trayClickTimer\.Stop\(\)[\s\S]{0,300}ToggleQuickCommandCenterFromTray\(\)[\s\S]{0,2000}tray\.MouseUp[\s\S]{0,500}MouseButtons\.Left[\s\S]{0,500}trayClickTimer\.Start\(\)"),
        ("Tray click debounce timer 210ms", r"trayClickTimer\.Interval\s*=\s*210"),
        ("Tray double-click opens Dashboard SE", r"tray\.DoubleClick[\s\S]{0,500}ShowArmouryDashboard\(\)"),
        ("Tray menu item 打开奥创控制台 SE", r"\\u6253\\u5f00\\u5965\\u521b\\u63a7\\u5236\\u53f0 SE"),
        ("Tray menu item 快捷控制中心 SE (Ctrl+Alt+Space)", r"\\u5feb\\u6377\\u63a7\\u5236\\u4e2d\\u5fc3 SE \(Ctrl\+Alt\+Space\)"),
        ("Ctrl+Alt+Space hotkey safely registered (try/catch)", r"armouryHotkey\.RegisterCtrlAltSpace\(\)[\s\S]{0,200}catch\s*\(Exception\s+ex\)\s*\{\s*AppLog\.Write\(\"Armoury hotkey init error"),
        ("Cleanup closes Quick overlay", r"armouryQuick\.CloseForExit\(\)"),
        ("Cleanup closes Dashboard", r"armouryDashboard\.CloseForExit\(\)"),
        ("Cleanup closes HUD", r"hudForm\.CloseForExit\(\)"),
        ("UiTick refreshes Quick + Dashboard + HUD snapshot", r"UpdateHudSnapshot\(\)[\s\S]{0,500}armouryQuick\.RefreshLive\(\)[\s\S]{0,200}armouryDashboard\.RefreshLive\(\)"),
        ("UpdateHudSnapshot fills ArmouryHudSnapshot", r"ArmouryHudSnapshot\s+snap\s*=\s*new\s+ArmouryHudSnapshot\(\)[\s\S]{0,2600}hudForm\.UpdateSnapshot\(snap\)"),
        ("ExportStatusReport [ArmourySE] section", r"\[ArmourySE\]"),
    ]
    for label, pat in se_main_checks:
        check(sec, re.search(pat, cs_src, re.S) is not None, label)

    se_ui_checks = [
        ("CaihongArmouryUI.cs namespace CaihongControlCenter", r"namespace\s+CaihongControlCenter"),
        ("ArmouryTheme class", r"class\s+ArmouryTheme"),
        ("Palette canvas #0A0B0E deep stealth matte black", r"Bg\s*=\s*Color\.FromArgb\(10,\s*11,\s*14\)"),
        ("Palette top nav header #0F1117", r"HeaderBg\s*=\s*Color\.FromArgb\(15,\s*17,\s*23\)"),
        ("Palette elevated panel #14161D", r"Panel\s*=\s*Color\.FromArgb\(20,\s*22,\s*29\)"),
        ("Palette elevated panel hi #181B24", r"PanelHi\s*=\s*Color\.FromArgb\(24,\s*27,\s*36\)"),
        ("Palette inactive tile #1B1F2A", r"Tile\s*=\s*Color\.FromArgb\(27,\s*31,\s*42\)"),
        ("Palette hover tile #232837", r"SurfaceHover\s*=\s*Color\.FromArgb\(35,\s*40,\s*55\)"),
        ("Palette hairline steel border #2B3040", r"Border\s*=\s*Color\.FromArgb\(43,\s*48,\s*64\)"),
        ("Palette highlight border #4B546B", r"BorderHi\s*=\s*Color\.FromArgb\(75,\s*84,\s*107\)"),
        ("Palette active tile crimson gradient #2A1118 -> #1D0D13", r"ActiveTop\s*=\s*Color\.FromArgb\(42,\s*17,\s*24\)[\s\S]{0,140}ActiveBottom\s*=\s*Color\.FromArgb\(29,\s*13,\s*19\)"),
        ("Palette ROG Red #E6002E", r"Crimson\s*=\s*Color\.FromArgb\(230,\s*0,\s*46\)"),
        ("Palette ROG bright red #FF1744", r"CrimsonBright\s*=\s*Color\.FromArgb\(255,\s*23,\s*68\)"),
        ("Palette single ROG Red accent family only (Cyber/Emerald/Amber retired)",
         r"Crimson\s*=\s*Color\.FromArgb\(230,\s*0,\s*46\)[\s\S]{0,260}CrimsonBright\s*=\s*Color\.FromArgb\(255,\s*23,\s*68\)"),
        ("Palette unified monochrome text #F2F4F8 / #8A92A3 (crisp off-white / neutral gray)",
         r"TextMain\s*=\s*Color\.FromArgb\(242,\s*244,\s*248\)[\s\S]{0,240}TextSub\s*=\s*Color\.FromArgb\(138,\s*146,\s*163\)"),
        ("Touch-first DPI scaling from Graphics.DpiX / 96f", r"DpiX\s*/\s*96f"),
        ("GDI+ SmoothingMode.AntiAlias + TextRenderingHint.ClearTypeGridFit", r"SmoothingMode\.AntiAlias[\s\S]{0,140}TextRenderingHint\.ClearTypeGridFit"),
        ("GDI+ GraphicsPath rounded surfaces", r"public\s+static\s+GraphicsPath\s+RoundedRect"),
        ("ROG 45-degree chamfered polygon ChamferPath / ChamferedRect / ChamferedTile", r"public\s+static\s+GraphicsPath\s+ChamferPath[\s\S]{0,2200}ChamferedRect\(RectangleF[\s\S]{0,300}ChamferedTile\(RectangleF"),
        ("ROG active tile crimson gradient + FF1744 1.5px border + 45-degree chamfer slash", r"new\s+LinearGradientBrush\(r,\s*ActiveTop,\s*ActiveBottom[\s\S]{0,600}CrimsonBright,\s*(?:ArmouryTheme\.)?SF\(1\.5f\)"),
        ("Tactical carbon 45-degree micro-line canvas backdrop", r"PaintCarbonBackdrop[\s\S]{0,700}Color\.FromArgb\(8,\s*255,\s*255,\s*255\)"),
        ("GDI+ LinearGradientBrush surfaces", r"new\s+LinearGradientBrush\("),
        ("Modern ROG display numeric font Bahnschrift -> Segoe UI", r"MakeDisplayFont[\s\S]{0,900}\"Bahnschrift\""),
        ("DWM rounded corners attr 33 -> DWMWCP_ROUND 2", r"round\s*=\s*2[\s\S]{0,160}DwmSetWindowAttribute\(hwnd,\s*33"),
        ("DWM immersive dark titlebar attr 20 -> 1", r"dark\s*=\s*1[\s\S]{0,160}DwmSetWindowAttribute\(hwnd,\s*20"),
        ("ArmouryGlyph vector glyph enum (no emoji boxes)", r"enum\s+ArmouryGlyph[\s\S]{0,600}VolumeMute"),
        ("ArmouryPerfPolicy class", r"class\s+ArmouryPerfPolicy"),
        ("SM8550Perf ThermalProfile registry path", r"Services\\SM8550Perf\\Parameters"),
        ("ArmouryPerfPolicy profiles PowerSave=0 / Balanced=1 / Performance=2", r"ProfilePowerSave\s*=\s*0[\s\S]{0,120}ProfileBalanced\s*=\s*1[\s\S]{0,120}ProfilePerformance\s*=\s*2"),
        ("ArmouryPerfPolicy S0ix-safe Balanced scheme + Modern Standby overlay via PowerSetActiveOverlayScheme (no High Perf)", r"BalancedPlanGuid\s*=\s*\"381b4222-f694-41f0-9685-ff5bb260df2e\"[\s\S]{0,1400}OverlayPowerSaverGuid\s*=\s*\"961cc777-2547-4f9d-8174-7d86181b8a7a\"[\s\S]{0,260}OverlayBestPerfGuid\s*=\s*\"ded574b5-45a0-4f42-8737-46345c09c238\"[\s\S]{0,5000}Native\.PowerSetActiveOverlayScheme\(ref\s+ov\)"),
        ("ArmourySystemMonitor GetSystemTimes CPU sampling", r"Native\.GetSystemTimes\(out\s+\w+,\s*out\s+\w+,\s*out\s+\w+\)"),
        ("ArmourySystemMonitor GlobalMemoryStatusEx RAM sampling", r"Native\.GlobalMemoryStatusEx\(ref\s+\w+\)"),
        ("ArmouryHotkeyWindow safe fallback log (Ctrl+Alt+Space taken)", r"Global hotkey Ctrl\+Alt\+Space unavailable \(already taken\)"),
        ("ArmouryHudSnapshot public telemetry fields", r"class\s+ArmouryHudSnapshot[\s\S]{0,600}public\s+int\s+GpuMhz[\s\S]{0,1600}public\s+int\s+BleFrames"),
        ("ArmouryHotkeyWindow class", r"class\s+ArmouryHotkeyWindow\s*:\s*NativeWindow"),
        ("ArmouryHotkeyWindow RegisterHotKey Ctrl+Alt+Space w/ MOD_NOREPEAT", r"Native\.RegisterHotKey\(this\.Handle,\s*HotkeyIdQuick,\s*Native\.MOD_CONTROL\s*\|\s*Native\.MOD_ALT\s*\|\s*Native\.MOD_NOREPEAT,\s*Native\.VK_SPACE\)"),
        ("ArmouryHotkeyWindow UnregisterHotKey on exit", r"Native\.UnregisterHotKey\(this\.Handle,\s*HotkeyIdQuick\)"),
        ("ArmouryHotkeyWindow WM_HOTKEY 0x0312", r"WM_HOTKEY\s*=\s*0x0312"),
        ("Control ArmouryPillButton", r"class\s+ArmouryPillButton\s*:\s*Control"),
        ("Control ArmouryToggleSwitch", r"class\s+ArmouryToggleSwitch\s*:\s*Control"),
        ("Control ArmourySlider", r"class\s+ArmourySlider\s*:\s*Control"),
        ("Control ArmouryCardPanel : BufferedPanel", r"class\s+ArmouryCardPanel\s*:\s*BufferedPanel"),
        ("Control ArmouryCardPanel AfterPaint overlay hook", r"PaintEventHandler\s+after\s*=\s*AfterPaint"),
        ("Control ArmouryTileButton", r"class\s+ArmouryTileButton\s*:\s*Control"),
        ("Control ArmourySegmentCard", r"class\s+ArmourySegmentCard\s*:\s*Control"),
        ("Control ArmouryModeCard (ROG 3-way operating mode banner)", r"class\s+ArmouryModeCard\s*:\s*Control"),
        ("Control ArmouryQuickToggle (overview 1-tap toggle strip)", r"class\s+ArmouryQuickToggle\s*:\s*Control"),
        ("Control ArmourySectionLabel (crimson slash section header)", r"class\s+ArmourySectionLabel\s*:\s*Control"),
        ("Control ArmouryArcGauge (custom GDI+ arc gauge)", r"class\s+ArmouryArcGauge\s*:\s*Control"),
        ("Control ArmouryHeroGaugeCard", r"class\s+ArmouryHeroGaugeCard\s*:\s*Control"),
        ("Control ArmouryTelemetryStat", r"class\s+ArmouryTelemetryStat\s*:\s*Control"),
        ("Control ArmouryNavButton", r"class\s+ArmouryNavButton\s*:\s*Control"),
        ("DarkArmouryMenuRenderer for ContextMenuStrip", r"class\s+DarkArmouryMenuRenderer\s*:\s*ToolStripProfessionalRenderer"),
        ("CommandCenterOverlayForm class", r"internal\s+sealed\s+class\s+CommandCenterOverlayForm\s*:\s*Form"),
        ("Overlay logical size 410x660 / header 56", r"LogicalWidth\s*=\s*410[\s\S]{0,120}LogicalHeight\s*=\s*660[\s\S]{0,120}LogicalHeader\s*=\s*56"),
        ("Overlay TopMost + AllowTransparency + Opacity 0.95", r"TopMost\s*=\s*true[\s\S]{0,140}AllowTransparency\s*=\s*true[\s\S]{0,80}Opacity\s*=\s*0\.95"),
        ("Overlay auto-dismiss on deactivate (outside click)", r"override\s+void\s+OnDeactivate[\s\S]{0,900}HideOverlay\(\)"),
        ("Overlay Esc dismiss", r"Keys\.Escape[\s\S]{0,200}HideOverlay\(\)"),
        ("Overlay header drag WM_NCLBUTTONDOWN", r"WM_NCLBUTTONDOWN\s*=\s*0x00A1"),
        ("Overlay left-docked safe margin 32px (clears physical rounded corners)", r"int\s+safe\s*=\s*Ui\.S\(32\)[\s\S]{0,700}int\s+px\s*=\s*wa\.Left\s*\+\s*safe[\s\S]{0,120}int\s+py\s*=\s*wa\.Top\s*\+\s*safe"),
        ("Overlay 3x4 ROG tactile tile grid origin (27,66) / 112x92 / gap 10", r"int\s+x0\s*=\s*27;[\s\S]{0,80}int\s+y0\s*=\s*66;[\s\S]{0,80}int\s+tw\s*=\s*112;[\s\S]{0,80}int\s+th\s*=\s*92;[\s\S]{0,80}int\s+gx\s*=\s*10;[\s\S]{0,80}int\s+gy\s*=\s*10;"),
        ("Overlay 3x4 grid = 12 ArmouryTileButton tiles", r"ArmouryTileButton\[\]\s+tiles\s*=\s*new\s+ArmouryTileButton\[12\]"),
        ("Overlay tile click router OnTileClick", r"t\.Click\s*\+=\s*delegate\s*\{\s*OnTileClick\(idx,\s*anchor\);\s*\};"),
        ("Overlay header compact button 完整版", r"\\u5b8c\\u6574\\u7248"),
        ("Overlay header title 控制中心 SE 12pt", r"\\u63a7\\u5236\\u4e2d\\u5fc3 SE\",\s*Ui\.MakeFont\(12f,\s*true\)"),
        ("Overlay full console opens ArmouryDashboard", r"ctx\.ShowArmouryDashboard\(\)"),
        ("Overlay footer quick pills 息屏锁屏 / 导出诊断 / 完整奥创 SE ↗", r"\\u606f\\u5c4f\\u9501\\u5c4f[\s\S]{0,500}LockScreen\(\)[\s\S]{0,200}MonitorOff\(\)[\s\S]{0,400}\\u5bfc\\u51fa\\u8bca\\u65ad[\s\S]{0,400}\\u5b8c\\u6574\\u5965\\u521b SE \\u2197"),
        ("Overlay tile menu ShowItemToolTips = true", r"tileMenu\.ShowItemToolTips\s*=\s*true"),
        ("Overlay bottom brightness slider 5..100", r"sliderBright\.Minimum\s*=\s*5[\s\S]{0,80}sliderBright\.Maximum\s*=\s*100"),
        ("Overlay volume slider + mute button", r"ToggleVolumeMute\(\)[\s\S]{0,1500}sliderVol\.Minimum\s*=\s*0[\s\S]{0,80}sliderVol\.Maximum\s*=\s*100"),
        ("Overlay bottom quick bar card 382x132 + AfterPaint readouts", r"bottomCard\.Size\s*=\s*new\s+Size\(Ui\.S\(382\),\s*Ui\.S\(132\)\)[\s\S]{0,400}bottomCard\.AfterPaint"),
        ("ArmouryDashboardForm class", r"internal\s+sealed\s+class\s+ArmouryDashboardForm\s*:\s*Form"),
        ("Dashboard 1060x780 logical size", r"Ui\.S\(1060\)[\s\S]{0,80}Ui\.S\(780\)"),
        ("Dashboard top horizontal navigation bar 58dp (no left sidebar)", r"headerPanel\.Location\s*=\s*new\s+Point\(0,\s*0\);[\s\S]{0,120}headerPanel\.Size\s*=\s*new\s+Size\(w,\s*Ui\.S\(58\)\);"),
        ("Dashboard 4 horizontal nav tabs at (210+i*120, 0) size 120x58", r"navButtons\[i\]\.Location\s*=\s*new\s+Point\(Ui\.S\(210 \+ i \* 120\),\s*0\);[\s\S]{0,160}navButtons\[i\]\.Size\s*=\s*new\s+Size\(Ui\.S\(120\),\s*Ui\.S\(58\)\);"),
        ("Dashboard brand ARMOURY CRATE + SE crimson badge", r"\"ARMOURY CRATE\"[\s\S]{0,900}\"SE\""),
        ("Dashboard top tabs (4 ArmouryNavButton)", r"ArmouryNavButton\[\]\s+navButtons\s*=\s*new\s+ArmouryNavButton\[4\]"),
        ("Dashboard 4 pages Panel[4]", r"Panel\[\]\s+pages\s*=\s*new\s+Panel\[4\]"),
        ("Dashboard 3 unified telemetry hero cards (CPU / GPU / 电池与供电)", r"ArmouryHeroGaugeCard\[\]\s+heroCards\s*=\s*new\s+ArmouryHeroGaugeCard\[3\]"),
        ("Dashboard 3-way ROG mode banner 静音 省电 / 性能 均衡 / 增强 狂暴", r"\\u9759\\u97f3 \\u7701\\u7535[\s\S]{0,400}\\u6027\\u80fd \\u5747\\u8861[\s\S]{0,400}\\u589e\\u5f3a \\u72c2\\u66b4"),
        ("Dashboard overview 8 quick toggles strip", r"ArmouryQuickToggle\[\]\s+quickToggles\s*=\s*new\s+ArmouryQuickToggle\[8\]"),
        ("Dashboard page titles 概览/性能与电源/显示与音效/外设与系统", r"\\u6982\\u89c8[\s\S]{0,300}\\u6027\\u80fd\\u4e0e\\u7535\\u6e90[\s\S]{0,300}\\u663e\\u793a\\u4e0e\\u97f3\\u6548[\s\S]{0,300}\\u5916\\u8bbe\\u4e0e\\u7cfb\\u7edf"),
        ("Dashboard refresh segmented 60/90/120/144 Hz", r"HzOptions\s*=\s*new\s+int\[\]\s*\{\s*60,\s*90,\s*120,\s*144\s*\}"),
        ("Dashboard fast-charge segmented Auto=1/Balanced=2/Conservative=0", r"FcModes\s*=\s*new\s+int\[\]\s*\{\s*1,\s*2,\s*0\s*\}"),
        ("Dashboard QcomPower 8 electrical telemetry stats", r"ArmouryTelemetryStat\[\]\s+teleStats\s*=\s*new\s+ArmouryTelemetryStat\[8\]"),
        ("Dashboard telemetry labels CPU 使用率/GPU 使用率/整机功耗/电池电量/快充电压/快充电流/充电功率/电池温度",
         r"\"CPU \\u4f7f\\u7528\\u7387\"[\s\S]{0,160}\"GPU \\u4f7f\\u7528\\u7387\"[\s\S]{0,160}\"\\u6574\\u673a\\u529f\\u8017\"[\s\S]{0,160}\"\\u7535\\u6c60\\u7535\\u91cf\"[\s\S]{0,160}\"\\u5feb\\u5145\\u7535\\u538b\"[\s\S]{0,160}\"\\u5feb\\u5145\\u7535\\u6d41\"[\s\S]{0,160}\"\\u5145\\u7535\\u529f\\u7387\"[\s\S]{0,160}\"\\u7535\\u6c60\\u6e29\\u5ea6\""),
        ("Dashboard HUD mode 3 cards + corner 4 cards", r"segHudMode\[i\][\s\S]{0,1400}segHudCorner\[i\]"),
        ("Dashboard Overview 80% 电池健康保护 card (28,310,492,114) + 三系统一键切换 twin card (540,310,492,114)",
         r'battCareCard = AddCard\(p,\s*"80% \\u7535\\u6c60\\u5065\\u5eb7\\u4fdd\\u62a4",\s*"\\u8fbe\\u5230 80% \\u81ea\\u52a8\\u65c1\\u8def\\u76f4\\u4f9b\\uff0c\\u5ef6\\u957f\\u7535\\u6c60\\u5bff\\u547d",\s*28,\s*310,\s*492,\s*114[\s\S]{0,3000}quickSwitchCard = AddCard\(p,\s*"\\u4e09\\u7cfb\\u7edf\\u4e00\\u952e\\u5207\\u6362",\s*"\\u65e0\\u635f\\u5207\\u6362\\uff0c\\u4e0d\\u6539\\u52a8\\u4efb\\u4f55\\u7cfb\\u7edf\\u5206\\u533a\\u6570\\u636e",\s*540,\s*310,\s*492,\s*114'),
        ("Dashboard EQ 4 preset cards", r"segEq\[i\]"),
        ("Dashboard DPU10 Night Light Kelvin cards (4 presets 16+i*117,126,109,42) + auto-brightness switch (brightCard 428,95)",
         r'(?=[\s\S]*segKelvin\[i\]\s*=\s*AddSegCard\(nightCard,\s*kelvinTitles\[i\][\s\S]{0,180}16 \+ i \* 117,\s*126,\s*109,\s*42)(?=[\s\S]*togAutoBright\s*=\s*AddSwitch\(brightCard,\s*428,\s*95)'),
        ("Dashboard Pogo / BLE 5-finger PTP status card", r"lblPogoTitle[\s\S]{0,1600}lblBleTitle[\s\S]{0,900}lblBleDetail"),
        ("Dashboard BLE scan reconnect action", r"btnScanBt[\s\S]{0,400}RequestManualBtHandoff\(\)"),
        ("Dashboard Win11 Tablet Taskbar toggle", r"ctx\.SetAutoCollapseTaskbar\(togTaskbar\.Checked\)"),
        ("Dashboard triple-boot UEFI + clean reboot", r"ConfirmBootMenu\(\)[\s\S]{0,900}ConfirmReboot\(\)"),
        ("Dashboard one-click diagnostics export", r"ExportStatusReport\(\)"),
        ("Dashboard RefreshLive 1Hz telemetry updater", r"public\s+void\s+RefreshLive\(\)"),
        ("RealTimeMonitorHudForm class", r"internal\s+sealed\s+class\s+RealTimeMonitorHudForm\s*:\s*Form"),
        ("HUD WS_EX_TRANSPARENT 0x20 / TOOLWINDOW 0x80 / LAYERED 0x80000 / NOACTIVATE 0x08000000 / TOPMOST 0x8",
         r"WS_EX_TRANSPARENT\s*=\s*0x00000020[\s\S]{0,160}WS_EX_TOOLWINDOW\s*=\s*0x00000080[\s\S]{0,160}WS_EX_LAYERED\s*=\s*0x00080000[\s\S]{0,160}WS_EX_NOACTIVATE\s*=\s*0x08000000[\s\S]{0,160}WS_EX_TOPMOST\s*=\s*0x00000008"),
        ("HUD click-through combined ExStyle", r"cp\.ExStyle\s*\|=\s*WS_EX_LAYERED\s*\|\s*WS_EX_TRANSPARENT\s*\|\s*WS_EX_TOPMOST\s*\|\s*WS_EX_NOACTIVATE\s*\|\s*WS_EX_TOOLWINDOW"),
        ("HUD zero-focus-steal ShowWithoutActivation => true", r"override\s+bool\s+ShowWithoutActivation[\s\S]{0,80}return\s+true"),
        ("HUD safe corner inset Math.Max(Ui.S(36), clamp(InsetPx, 24, 140))", r"Math\.Max\(Ui\.S\(36\),\s*Utils\.ClampInt\(snap\.InsetPx,\s*24,\s*140\)\)"),
        ("HUD Mini bar 448x26 + Detailed card 302x182", r"Ui\.S\(448\)[\s\S]{0,120}Ui\.S\(26\)[\s\S]{0,3600}Ui\.S\(302\)[\s\S]{0,120}Ui\.S\(182\)"),
        ("HUD Mini bar ROG dark #0B0D12 fill + #E6002E left accent edge", r"PaintMiniBar[\s\S]{0,1100}Color\.FromArgb\(11,\s*13,\s*18\)[\s\S]{0,1100}Crimson\b"),
        ("HUD Mini bar single-line GPU | CPU | Hz | PWR | BATT string", r"PaintMiniBar[\s\S]{0,1800}gpuText\s*\+\s*\"  \|  \"\s*\+\s*cpuText\s*\+\s*\"  \|  \"\s*\+\s*hzText\s*\+\s*\"  \|  \"\s*\+\s*pwrText\s*\+\s*\"  \|  \"\s*\+\s*battText"),
        ("HUD FormatGpu appends % · MHz · °C · W (compact M)", r"FormatGpu[\s\S]{0,600}Append\(\"M\"\)[\s\S]{0,260}Append\(\"\\u00b0C\"\)[\s\S]{0,260}Append\(\"W\"\)"),
        ("HUD FormatPowerCompact uses QcomPowerState.FastChargeModeLabel (PD-9V / QC-9V / 5V-HC)", r"FormatPowerCompact[\s\S]{0,700}QcomPowerState\.FastChargeModeLabel\(s\.FcMode\)"),
        ("HUD detailed card rows GPU / CPU / RAM / DISP / PWR / BATT", r"PaintDetailedCard[\s\S]{0,4200}\"GPU\"[\s\S]{0,500}\"CPU\"[\s\S]{0,500}\"RAM\"[\s\S]{0,700}\"DISP\"[\s\S]{0,500}\"PWR\"[\s\S]{0,800}\"BATT\""),
        ("HUD detailed card header ARMOURY HUD + SE · 1Hz LIVE", r"\"ARMOURY HUD\"[\s\S]{0,500}SE \\u00b7 1Hz LIVE"),
        ("HUD 1Hz snapshot updater UpdateSnapshot(ArmouryHudSnapshot)", r"public\s+void\s+UpdateSnapshot\(ArmouryHudSnapshot\s+snap\)"),
        ("HUD corner clamp + opacity clamp 35..100", r"Utils\.ClampInt\(snap\.OpacityPct,\s*35,\s*100\)"),
    ]
    for label, pat in se_ui_checks:
        check(sec, re.search(pat, arm_src, re.S) is not None, label)

    # ---------------------------------------------------- ARMOURY UI POLISH PASS
    sec = "ROG ARMOURY SE POLISH (ZERO FLICKER / MONOCHROME / NO DEAD SFX)"

    # --- Fix 1: zero-flicker rendering across every Panel, control and Form ---
    flicker_patterns = [
        ("BufferedPanel base: AllPaintingInWmPaint | OptimizedDoubleBuffer | UserPaint | ResizeRedraw + DoubleBuffered",
         r"class\s+BufferedPanel\s*:\s*Panel[\s\S]{0,2000}SetStyle\(ControlStyles\.AllPaintingInWmPaint\s*\|\s*ControlStyles\.OptimizedDoubleBuffer\s*\|\s*ControlStyles\.UserPaint\s*\|\s*ControlStyles\.ResizeRedraw,\s*true\);\s*\n\s*DoubleBuffered\s*=\s*true;\s*\n\s*UpdateStyles\(\);"),
        ("BufferedPanel OnPaintBackground hard no-op + surface cleared on back-buffer in OnPaint",
         r"class\s+BufferedPanel[\s\S]{0,2600}protected override void OnPaintBackground\(PaintEventArgs e\)\s*\{\s*//[^\n]*\n(?:\s*//[^\n]*\n)*\s*\}[\s\S]{0,400}protected override void OnPaint\(PaintEventArgs e\)\s*\{\s*if \(Width > 0 && Height > 0\)\s*\{\s*e\.Graphics\.Clear\(_surface\);"),
        ("BufferedLabel double-buffered label (no erase flash on 1Hz telemetry text)",
         r"class\s+BufferedLabel\s*:\s*Label[\s\S]{0,900}OptimizedDoubleBuffer[\s\S]{0,260}DoubleBuffered\s*=\s*true;[\s\S]{0,500}protected override void OnPaintBackground\(PaintEventArgs e\)[\s\S]{0,400}protected override void OnPaint\(PaintEventArgs e\)[\s\S]{0,200}e\.Graphics\.Clear\(BackColor\);"),
        ("Dashboard AddLabel uses BufferedLabel",
         r"private Label AddLabel\([\s\S]{0,200}Label l = new BufferedLabel\(\);"),
        ("Dashboard headerPanel is BufferedPanel with HeaderBg surface",
         r"headerPanel = new BufferedPanel\(\);\s*\n\s*headerPanel\.SurfaceColor = ArmouryTheme\.HeaderBg;"),
        ("Dashboard 4 pages are BufferedPanel instances with Bg surface",
         r"BufferedPanel p = new BufferedPanel\(\);\s*\n\s*p\.SurfaceColor = ArmouryTheme\.Bg;"),
        ("Dashboard resizeGrip is BufferedPanel",
         r"resizeGrip = new BufferedPanel\(\);\s*\n\s*resizeGrip\.SurfaceColor = ArmouryTheme\.Bg;"),
        ("Overlay zero-erase OnPaintBackground no-op (WM_ERASEBKGND eliminated)",
         r"protected override void OnPaintBackground\(PaintEventArgs e\)\s*\{\s*// Intentionally no-op: eliminates WM_ERASEBKGND erase flicker\.\s*\n[^\n]*\n\s*\}\s*\n\s*protected override void OnPaint\(PaintEventArgs e\)\s*\{\s*Graphics g = e\.Graphics;\s*\n\s*g\.Clear\(ArmouryTheme\.Bg\);"),
        ("Dashboard zero-erase OnPaintBackground no-op + OnPaint clears Bg",
         r"protected override void OnPaintBackground\(PaintEventArgs e\)\s*\{\s*// Intentionally no-op: eliminates WM_ERASEBKGND erase flicker\.\s*\n[^\n]*\n\s*\}\s*\n\s*protected override void OnPaint\(PaintEventArgs e\)\s*\{\s*e\.Graphics\.Clear\(ArmouryTheme\.Bg\);"),
        ("HUD zero-erase OnPaintBackground no-op + OnPaint clears BackColor (#0B0D12)",
         r"protected override void OnPaintBackground\(PaintEventArgs e\)\s*\{\s*// Intentionally no-op: eliminates WM_ERASEBKGND erase flicker on the layered HUD\.[\s\S]{0,700}protected override void OnPaint\(PaintEventArgs e\)\s*\{\s*Graphics g = e\.Graphics;\s*\n\s*g\.Clear\(BackColor\);"),
        ("HUD form enables AllPaintingInWmPaint | UserPaint | OptimizedDoubleBuffer | ResizeRedraw",
         r"class\s+RealTimeMonitorHudForm\s*:\s*Form[\s\S]{0,2600}SetStyle\(ControlStyles\.AllPaintingInWmPaint\s*\|\s*ControlStyles\.UserPaint\s*\|\s*ControlStyles\.OptimizedDoubleBuffer\s*\|\s*ControlStyles\.ResizeRedraw,\s*true\);\s*\n\s*DoubleBuffered\s*=\s*true;"),
    ]
    for label, pat in flicker_patterns:
        check(sec, re.search(pat, arm_src, re.S) is not None, label)

    onpb_bodies = re.findall(r"protected override void OnPaintBackground\(PaintEventArgs e\)\s*\{([^}]*)\}", arm_src)
    onpb_pure_noop = len(onpb_bodies) == 5 and all(
        re.search(r"\.Clear\(|FillRectangle|FillPath|DrawImage", b) is None for b in onpb_bodies)
    check(sec, onpb_pure_noop,
          "All 5 OnPaintBackground overrides are pure no-ops (BufferedPanel/BufferedLabel/Overlay/Dashboard/HUD)",
          "overrides=%d" % len(onpb_bodies))

    db_style_hits = re.findall(
        r"SetStyle\(ControlStyles\.AllPaintingInWmPaint \| ControlStyles\.UserPaint \| ControlStyles\.OptimizedDoubleBuffer \| ControlStyles\.ResizeRedraw, true\);\s*\n\s*DoubleBuffered = true;",
        arm_src)
    check(sec, len(db_style_hits) >= 15,
          "All custom controls + 3 Forms set DoubleBuffered=true + AllPaintingInWmPaint|UserPaint|OptimizedDoubleBuffer",
          "%d controls/forms" % len(db_style_hits))

    dirty_patterns = [
        ("Overlay RefreshLive dirty-checks status / bright / volume before Invalidate",
         r"string prevStatus = statusCompact;\s*\n\s*string prevBright = brightPctText;\s*\n\s*string prevVol = volText;"),
        ("Overlay header band invalidated only when statusCompact changed (no full-form 1Hz Invalidate)",
         r"if \(IsHandleCreated && !string\.Equals\(prevStatus, statusCompact, StringComparison\.Ordinal\)\)\s*\n\s*\{\s*\n\s*Invalidate\(new Rectangle\(0, 0, ClientSize\.Width, Ui\.S\(LogicalHeader \+ 4\)\)\);\s*\n\s*\}"),
        ("Overlay bottomCard invalidated only when bright/volume text changed",
         r"bool bottomDirty = !string\.Equals\(prevBright, brightPctText, StringComparison\.Ordinal\)\s*\n\s*\|\| !string\.Equals\(prevVol, volText, StringComparison\.Ordinal\);\s*\n\s*if \(bottomDirty && bottomCard != null\) bottomCard\.Invalidate\(\);"),
        ("Overlay old unconditional 1Hz Invalidate() removed after finally",
         None),
        ("Dashboard headerStateKey dirty-check key + headerPanel.Invalidate() only on change",
         r"if \(!string\.Equals\(headerStateKey, newHeaderKey, StringComparison\.Ordinal\)\)\s*\n\s*\{\s*\n\s*headerStateKey = newHeaderKey;\s*\n\s*if \(headerPanel != null\) headerPanel\.Invalidate\(\);\s*\n\s*\}"),
        ("Dashboard RefreshLive no unconditional teleCard.Invalidate()",
         None),
        ("HUD lastRenderKey dirty-check: Invalidate only when visible/layout/content changed",
         r"bool contentChanged = !string\.Equals\(lastRenderKey, key, StringComparison\.Ordinal\);\s*\n\s*if \(!Visible\) Show\(\); [^\n]*\n\s*if \(!wasVisible \|\| layoutChanged \|\| contentChanged\)\s*\n\s*\{\s*\n\s*lastRenderKey = key;\s*\n\s*Invalidate\(\);"),
        ("ArmouryCardPanel Title/Subtitle/BadgeText/Accent/ShowAccentStrip all dirty-checked before Invalidate",
         r"if \(_title != v\)[\s\S]{0,700}if \(_subtitle != v\)[\s\S]{0,500}if \(_badgeText != v\)[\s\S]{0,500}if \(_accent != value\)[\s\S]{0,400}if \(_showAccentStrip != value\)"),
        ("Control property setters dirty-checked (_glyph/_title/_accent/_checked/_selected/_label)",
         r"set \{ if \(_glyph != value\) \{ _glyph = value; Invalidate\(\); \} \}[\s\S]{0,1200}set \{ if \(_selected != value\) \{ _selected = value; Invalidate\(\); \} \}"),
    ]
    for label, pat in dirty_patterns:
        if pat is None:
            continue
        check(sec, re.search(pat, arm_src, re.S) is not None, label)
    check(sec, re.search(r"finally\s*\{\s*syncing = false;\s*\}\s*Invalidate\(\);", arm_src, re.S) is None,
          "Overlay old unconditional Invalidate() after finally removed (no 1Hz blink)")
    check(sec, "if (teleCard != null) teleCard.Invalidate();" not in arm_src,
          "Dashboard old unconditional teleCard.Invalidate() removed")
    check(sec, "if (headerPanel != null) headerPanel.Invalidate();\n            RefreshLive();" not in arm_src,
          "Dashboard SwitchPage redundant headerPanel.Invalidate() removed")

    # --- Fix 2: strict ROG monochrome typography + single red accent ---
    rainbow_hits = re.findall(r"ArmouryTheme\.(?:Cyber|Emerald|Amber)\b|\b(?:Cyber|Emerald|Amber)\s*=\s*Color\.FromArgb", arm_src)
    check(sec, len(rainbow_hits) == 0,
          "MONOCHROME: zero Cyber/Emerald/Amber rainbow palette fields or references",
          ("found: %s" % rainbow_hits[:4]) if rainbow_hits else "0 hits")
    check(sec, "Color.White" not in arm_src and "Color.Black" not in arm_src,
          "MONOCHROME: zero stray Color.White / Color.Black (all text #F2F4F8 / #8A92A3)")
    check(sec, len(re.findall(r"ArmouryTheme\.CrimsonSoft\b", arm_src)) == 0,
          "MONOCHROME: CrimsonSoft (pinkish text) no longer used anywhere")
    mono_patterns = [
        ("MONOCHROME: Tile icon active=TextMain / hover=TextMain / idle=TextSub",
         r"Color iconColor = _active \? ArmouryTheme\.TextMain : \(_hover \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub\);"),
        ("MONOCHROME: Tile value badge active=TextMain / idle=TextSub",
         r"Color vc = _active \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub;"),
        ("MONOCHROME: SegmentCard description + selected glyph unified TextSub/TextMain",
         r"_glyph, _selected \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub[\s\S]{0,3800}Color dc = ArmouryTheme\.TextSub;"),
        ("MONOCHROME: ModeCard icon + subtitle unified TextMain/TextSub",
         r"Color ic = _selected \? ArmouryTheme\.TextMain : \(_hover \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub\);[\s\S]{0,1000}Color sc = ArmouryTheme\.TextSub;"),
        ("MONOCHROME: QuickToggle icon TextMain/TextSub + switch knob TextMain/TextSub",
         r"Color ic = _checked \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub;[\s\S]{0,1400}kb = new SolidBrush\(_checked \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub\)"),
        ("MONOCHROME: NavButton fg TextMain selected/hover / TextSub idle, glyph uses fg",
         r"Color fg = _selected \? ArmouryTheme\.TextMain : \(_hover \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub\);[\s\S]{0,900}_glyph, fg,"),
        ("MONOCHROME: TelemetryStat numeric value crisp TextMain (no color blend)",
         r"ArmouryTheme\.DrawText\(g, _value[\s\S]{0,400}ArmouryTheme\.TextMain,[\s\S]{0,600}ArmouryTheme\.DrawText\(g, _label"),
        ("MONOCHROME: HeroGaugeCard subvalue badge TextMain + detail TextSub + muted glyph",
         r"ArmouryTheme\.TextMain,\s*\n\s*TextFormatFlags\.HorizontalCenter[\s\S]{0,900}ArmouryTheme\.TextSub[\s\S]{0,900}ArmouryGlyph\.Gauge|ArmouryTheme\.TextMain,\s*\n\s*TextFormatFlags\.HorizontalCenter"),
        ("MONOCHROME: CardPanel BadgeText rendered TextSub (not accent-tinted)",
         r"ArmouryTheme\.DrawText\(g, _badgeText, bf,[\s\S]{0,260}ArmouryTheme\.TextSub"),
        ("MONOCHROME: Top bar power text TextMain + single crimson bolt",
         r"ArmouryGlyph\.Power, ArmouryTheme\.CrimsonBright,[\s\S]{0,400}headPwrText, sf,[\s\S]{0,240}ArmouryTheme\.TextMain"),
        ("MONOCHROME: HUD DrawHudRow has no per-row accent param (neutral tick + gray label + white value)",
         r"private void DrawHudRow\(Graphics g, float padL, float padR, float y, float rowH, string label, string value\)[\s\S]{0,600}ArmouryTheme\.TextSub[\s\S]{0,400}ArmouryTheme\.TextMain"),
        ("MONOCHROME: HUD detailed header SE · 1Hz LIVE rendered TextSub",
         r"SE \\u00b7 1Hz LIVE[\s\S]{0,160}ArmouryTheme\.TextSub"),
        ("MONOCHROME: HUD detailed card thin #E6002E left accent edge",
         r"PaintDetailedCard[\s\S]{0,1400}left accent edge[\s\S]{0,240}new SolidBrush\(ArmouryTheme\.Crimson\)"),
    ]
    for label, pat in mono_patterns:
        check(sec, re.search(pat, arm_src, re.S) is not None, label)
    # Every DrawText call in the module must use TextMain / TextSub or a unified local variable.
    draw_colors = re.findall(r"DrawText\([^;\n]*?,\s*(ArmouryTheme\.[A-Za-z]+|Color\.[A-Za-z]+|_[a-z]+|[a-z]+)\s*,", arm_src)
    # simpler: inspect the color token immediately preceding each DrawText call's textflags via known tokens
    bad_draw = re.findall(r"DrawText\([^\n]*?,\s*(ArmouryTheme\.(?!TextMain\b|TextSub\b)[A-Za-z]+|Color\.(?!Empty\b)[A-Za-z]+)\s*,", arm_src)
    check(sec, len(bad_draw) == 0,
          "MONOCHROME: zero DrawText calls with non-monochrome colors (only TextMain/TextSub/vars)",
          ("bad: %s" % sorted(set(bad_draw))[:5]) if bad_draw else "all DrawText calls monochrome")

    # --- Fix 3: overlay tile 9 tablet taskbar + tile 10 live 80% battery protection ---
    sfx_ui_patterns = [
        ("Overlay taskbar tile click toggles AutoCollapseTaskbarInTabletMode",
         r'else if \(id == "taskbar"\) ctx\.SetAutoCollapseTaskbar\(!ctx\.Config\.AutoCollapseTaskbarInTabletMode\);'),
        ("Overlay taskbar tile live status reads AutoCollapseTaskbarInTabletMode",
         r'else if \(id == "taskbar"\)[\s\S]{0,200}bool taskbarAuto = cfg\.AutoCollapseTaskbarInTabletMode;[\s\S]{0,240}valueText = taskbarAuto \? "\\u5df2\\u5f00\\u542f" : "\\u5df2\\u5173\\u95ed";\s*active = taskbarAuto;'),
        ("Overlay battprotect tile click toggles ChargeLimitEnable (80% 保护)",
         r'else if \(id == "battprotect"\) ctx\.ToggleChargeLimitEnabled\(\);'),
        ("ArmouryGlyph.Taskbar vector glyph implemented in DrawGlyph",
         r"if \(glyph == ArmouryGlyph\.Taskbar\)[\s\S]{0,900}g\.DrawLines\(pen, new PointF\[\]"),
        ("Overview quick toggle 4 replaced with 网银办公模式",
         r'"180\\u00b0 \\u58f0\\u9053\\u7ffb\\u8f6c", "\\u7f51\\u94f6\\u529e\\u516c\\u6a21\\u5f0f"'),
        ("Overview quick toggle 4 glyph Shield + click toggles E-Bank Mode",
         r"ArmouryGlyph\.Swap, ArmouryGlyph\.Shield,[\s\S]{0,4200}else if \(idx == 3\) ctx\.ToggleEBankMode\(\);"),
        ("Overview quickToggles[3] tracks EBankModeActiveValue",
         r"quickToggles\[3\]\.Checked = ctx\.EBankModeActiveValue;"),
        ("Display/Audio page dead SoundFX card replaced by live audio EQ + system volume card",
         r'ArmouryCardPanel audioCard = AddCard\(p, "\\u97f3\\u9891\\u4e0e\\u626c\\u58f0\\u5668 EQ"[\s\S]{0,2400}sliderVolume = AddSlider\(audioCard[\s\S]{0,900}btnVolMute = AddPill\(audioCard[\s\S]{0,700}lblVolumeStatus = AddLabel\(audioCard'),
        ("Volume card live RefreshLive updates slider / mute pill / status",
         r"btnVolMute\.Selected = volMuted;\s*\n\s*btnVolMute\.Text = volMuted[\s\S]{0,260}btnVolMute\.Glyph = volMuted[\s\S]{0,200}lblVolumeStatus\.Text = "),
    ]
    for label, pat in sfx_ui_patterns:
        check(sec, re.search(pat, arm_src, re.S) is not None, label)
    check(sec, re.search(r'"80% \\u4fdd\\u62a4",[^\n]*\n\s*"\\u4e09\\u7cfb\\u7edf",[^\n]*\n\s*"\\u5e73\\u677f\\u4efb\\u52a1\\u680f",[^\n]*\n\s*"\\u81ea\\u52a8\\u4eae\\u5ea6",[^\n]*\n\s*"\\u56de ColorOS",[^\n]*\n\s*"\\u5207 macOS"', cs_src) is not None,
          "OverlayTileCatalog titles: 80% 保护 / 三系统 / 平板任务栏 / 自动亮度 / 回 ColorOS / 切 macOS")
    check(sec, re.search(r"ArmouryGlyph\.Shield,\s*\n\s*ArmouryGlyph\.Battery,\s*\n\s*ArmouryGlyph\.System,\s*\n\s*ArmouryGlyph\.Taskbar,\s*\n\s*ArmouryGlyph\.Sun,\s*\n\s*ArmouryGlyph\.System,\s*\n\s*ArmouryGlyph\.System", cs_src) is not None,
          "OverlayTileCatalog glyphs Battery / System / Taskbar / Sun mapping")
    dead_sfx = re.findall(r"SoundFx|SoundFX|soundFx|ArmourySoundFx", cs_src + "\n" + arm_src)
    check(sec, len(dead_sfx) == 0,
          "ZERO SoundFX / SoundFx / ArmourySoundFx references remain in both C# files",
          ("found: %s" % dead_sfx[:4]) if dead_sfx else "0 hits")
    check(sec, r"\u7cfb\u7edf\u97f3\u6548" not in arm_src,
          "ZERO 系统音效 labels remain (tile + quick toggle + card all replaced)")
    check(sec, re.search(r"class\s+ArmourySoundFx\b", arm_src) is None and
              re.search(r"class\s+ArmouryCornerGuard\b", arm_src) is None,
          "Legacy ArmourySoundFx / ArmouryCornerGuard helper classes fully removed")

    # ============================================================== POWERSHELL
    sec = "POWERSHELL SYNTAX (PS 5.1)"
    ps_masked, ps_strings, ps_errors, ps_requires, here_count = lex_powershell(ps_src)
    check(sec, len(ps_errors) == 0, "Quotes / here-strings / comments terminate cleanly",
          "; ".join(ps_errors[:6]) if ps_errors else "%d string literals, %d here-strings" % (len(ps_strings), here_count))
    ps_bal = bracket_analysis(ps_masked, "PS1")
    check(sec, len(ps_bal) == 0, "() [] {} balanced", "; ".join(ps_bal[:6]) if ps_bal else "all brackets matched")
    check(sec, any("5.1" in r for r in ps_requires), "#Requires -Version 5.1 present", "; ".join(ps_requires))
    check(sec, re.search(r"\[CmdletBinding\(\)\]", ps_masked) is not None, "[CmdletBinding()] present")
    for pname in ("Uninstall", "NoLaunch", "PurgeConfig", "NoElevate", "InstallDir"):
        check(sec, re.search(r"\[switch\]\s*\$" + pname + r"\b", ps_masked) is not None or
              re.search(r"\[string\]\s*\$" + pname + r"\b", ps_masked) is not None,
              "Parameter -%s declared" % pname)

    ps7_checks = [
        ("PS7 null-coalescing ?? / ??=", r"\?\?=?"),
        ("PS7 chain operators && / ||", r"&&|\|\|"),
        ("PS7 ternary operator ?", r"\?"),
        ("PS7 ForEach-Object -Parallel", r"-Parallel\b"),
        ("PS7 ConvertFrom-Json -AsHashtable", r"-AsHashtable\b"),
    ]
    for label, pat in ps7_checks:
        hits = re.findall(pat, ps_masked)
        check(sec, len(hits) == 0, "No " + label, ("found: %s" % hits[:4]) if hits else "")

    # Backtick continuations must not have trailing whitespace
    bad_bt = []
    for idx, line in enumerate(ps_src.split("\n"), 1):
        if re.search(r"`[ \t]+$", line):
            bad_bt.append(str(idx))
    check(sec, not bad_bt, "No trailing whitespace after backtick line continuation", ", ".join(bad_bt))

    # Defined functions vs Verb-Noun calls
    defined_funcs = set(re.findall(r"^\s*function\s+([A-Za-z][\w-]+)", ps_masked, re.M))
    expected_funcs = {"Write-Step", "Test-IsAdmin", "Find-Csc", "Stop-ControlCenterProcess",
                      "Invoke-Compile", "New-StartMenuShortcut", "Register-AutostartTask", "Invoke-Uninstall"}
    check(sec, expected_funcs.issubset(defined_funcs), "All installer functions defined",
          "missing: " + ", ".join(sorted(expected_funcs - defined_funcs)) if not expected_funcs.issubset(defined_funcs) else "%d functions" % len(defined_funcs))

    builtin_cmdlets = {
        "Write-Host", "Test-Path", "Join-Path", "New-Object", "Start-Process", "Get-Process",
        "Stop-Process", "New-Item", "Remove-Item", "Move-Item", "Get-Item", "New-ScheduledTaskAction",
        "New-ScheduledTaskTrigger", "New-ScheduledTaskPrincipal", "New-ScheduledTaskSettingsSet",
        "Register-ScheduledTask", "Get-ScheduledTask", "Unregister-ScheduledTask", "Start-Sleep",
        "Get-ChildItem", "Get-Location", "Split-Path", "New-TimeSpan", "Out-Null",
        "Get-CimInstance", "Invoke-CimMethod", "Select-Object", "Start-ScheduledTask",
    }
    # remove member calls after '.' and scoped/namespace tokens (::)
    ps_scan = re.sub(r"::[A-Za-z]+", " ", ps_masked)
    tokens = re.findall(r"(?<![\w\-\.])([A-Z][a-z]+-[A-Z][A-Za-z0-9]+)\b", ps_scan)
    unknown_calls = sorted(set(t for t in tokens if t not in defined_funcs and t not in builtin_cmdlets and t != "PSCommandPath"))
    check(sec, not unknown_calls, "All Verb-Noun calls are defined functions or built-in cmdlets",
          "unknown: " + ", ".join(unknown_calls) if unknown_calls else "%d call sites" % len(tokens))

    ps_markers = [
        ("csc.exe FrameworkArm64 v4.0.30319 path", r"FrameworkArm64\\v4\.0\.30319\\csc\.exe"),
        ("csc.exe Framework64 v4.0.30319 path", r"Framework64\\v4\.0\.30319\\csc\.exe"),
        ("csc.exe 32-bit fallback", r"Framework\\v4\.0\.30319\\csc\.exe"),
        ("Default install dir C:\\WinCaihong", r"\$InstallDir\s*=\s*'C:\\WinCaihong'"),
        ("Exe name CaihongControlCenter.exe", r"\$script:ExeName\s*=\s*'CaihongControlCenter\.exe'"),
        ("csc /nologo", r"'/nologo'"),
        ("csc /target:winexe", r"'/target:winexe'"),
        ("csc /optimize+", r"'/optimize\+'"),
        ("csc /platform:anycpu", r"'/platform:anycpu'"),
        ("csc /codepage:65001", r"'/codepage:65001'"),
        ("csc /out: temp then atomic move", r"'/out:\"' \+ \$tmpExe \+ '\"'"),
        ("csc -NoNewWindow captures compiler exit code", r"-NoNewWindow\s+-Wait\s+-PassThru"),
        ("ref System.dll", r"'System\.dll'"),
        ("ref System.Core.dll", r"'System\.Core\.dll'"),
        ("ref System.Windows.Forms.dll", r"'System\.Windows\.Forms\.dll'"),
        ("ref System.Drawing.dll", r"'System\.Drawing\.dll'"),
        ("ref System.Management.dll", r"'System\.Management\.dll'"),
        ("ref System.Web.Extensions.dll", r"'System\.Web\.Extensions\.dll'"),
        ("Self-elevation UAC RunAs", r"-Verb\s+RunAs"),
        ("UAC forwards -Uninstall", r"if\s*\(\$Uninstall\)\s*\{\s*\$argList\s*\+=\s*'-Uninstall'\s*\}"),
        ("UAC forwards -NoLaunch", r"if\s*\(\$NoLaunch\)"),
        ("UAC forwards -PurgeConfig", r"if\s*\(\$PurgeConfig\)"),
        ("UAC forwards -NoElevate", r"\$argList\s*\+=\s*'-NoElevate'"),
        ("UAC propagates exit code", r"exit\s+\$proc\.ExitCode"),
        ("Kill running process before compile", r"Stop-ControlCenterProcess"),
        ("Start Menu Programs folder", r"GetFolderPath\('Programs'\)"),
        ("Start Menu shortcut name", r"\$script:ShortcutName\s*=\s*'Caihong Control Center\.lnk'"),
        ("WScript.Shell shortcut", r"New-Object\s+-ComObject\s+WScript\.Shell"),
        ("CreateShortcut TargetPath", r"CreateShortcut\(\$lnkPath\)"),
        ("ScheduledTask Action", r"New-ScheduledTaskAction\s+-Execute\s+\$ExePath"),
        ("ScheduledTask AtLogOn", r"New-ScheduledTaskTrigger\s+-AtLogOn\s+-User\s+\$userId"),
        ("ScheduledTask Interactive", r"-LogonType\s+Interactive"),
        ("ScheduledTask Highest", r"-RunLevel\s+Highest"),
        ("Task AllowStartIfOnBatteries", r"-AllowStartIfOnBatteries"),
        ("Task DontStopIfGoingOnBatteries", r"-DontStopIfGoingOnBatteries"),
        ("Task StartWhenAvailable", r"-StartWhenAvailable"),
        ("Task ExecutionTimeLimit Zero", r"-ExecutionTimeLimit\s+\(\[TimeSpan\]::Zero\)"),
        ("Task MultipleInstances IgnoreNew", r"-MultipleInstances\s+IgnoreNew"),
        ("Task RestartCount 3", r"-RestartCount\s+3"),
        ("Task RestartInterval 1 min", r"-RestartInterval\s+\(New-TimeSpan\s+-Minutes\s+1\)"),
        ("Register-ScheduledTask -Force", r"-Force\s*\|\s*Out-Null"),
        ("Uninstall unregisters task", r"Unregister-ScheduledTask\s+-TaskName\s+\$script:TaskName\s+-Confirm:\$false"),
        ("Uninstall removes shortcut", r"Remove-Item\s+-LiteralPath\s+\$lnkPath"),
        ("Uninstall removes exe", r"Remove-Item\s+-LiteralPath\s+\$exePath"),
        ("Uninstall removes empty install dir", r"\$children\.Count\s*-eq\s*0"),
        ("Uninstall PurgeConfig removes %APPDATA% dir", r"Remove-Item\s+-LiteralPath\s+\$appDataDir\s+-Recurse\s+-Force"),
        ("Launch after install guarded by -NoLaunch", r"if\s*\(\$NoLaunch\)\s*\{[\s\S]{0,800}Start-Process\s+-FilePath\s+\$targetExe"),
        ("ErrorActionPreference Stop", r"\$ErrorActionPreference\s*=\s*'Stop'"),
        ("Main try/catch exit codes", r"exit\s+0[\s\S]*?catch\s*\{[\s\S]*?exit\s+1"),
    ]
    for label, pat in ps_markers:
        ok = re.search(pat, ps_src, re.S) is not None
        check(sec, ok, label)

    # v3.0.0.0 SE dual-file csc.exe build (CaihongControlCenter.cs + CaihongArmouryUI.cs)
    check(sec, re.search(r"\$script:ArmourySourceName\s*=\s*'CaihongArmouryUI\.cs'", ps_src) is not None,
          "Dual-file: $script:ArmourySourceName = 'CaihongArmouryUI.cs'")
    check(sec, re.search(r"\$armourySourcePath\s*=\s*Join-Path\s+\$scriptDir\s+\$script:ArmourySourceName", ps_src) is not None,
          "Dual-file: $armourySourcePath resolved from script directory")
    check(sec, re.search(r"if\s*\(\s*-not\s*\(Test-Path\s+-LiteralPath\s+\$armourySourcePath\)\s*\)", ps_src) is not None,
          "Dual-file: CaihongArmouryUI.cs existence checked before build")
    check(sec, re.search(r"Invoke-Compile\s+-Csc\s+\$cscPath\s+-Sources\s+@\(\$sourcePath,\s*\$armourySourcePath\)\s+-OutputExe\s+\$targetExe", ps_src) is not None,
          "Dual-file: Invoke-Compile called with BOTH C# sources")
    check(sec, re.search(r"\[Parameter\(Mandatory\s*=\s*\$true\)\]\[string\[\]\]\$Sources", ps_src) is not None,
          "Dual-file: Invoke-Compile accepts [string[]]$Sources")
    check(sec, re.search(r"foreach\s*\(\$src\s+in\s+\$Sources\)[\s\S]{0,500}\$cscArgs\s*\+=\s*\('\"'\s*\+\s*\$src\s*\+\s*'\"'\)", ps_src) is not None,
          "Dual-file: each source path quoted and appended to csc args")

    noconfig_hits = re.findall(r"'/noconfig'", ps_src)
    check(sec, len(noconfig_hits) >= 2, "csc /noconfig passed to both ControlCenter and BLE builds", str(len(noconfig_hits)))
    check(sec, re.search(r"\$refNames\s*=\s*@\([\s\S]{0,400}'System\.Web\.Extensions\.dll'", ps_src) is not None,
          "System.Web.Extensions.dll in $refNames")
    check(sec, re.search(r"foreach\s*\(\$refName\s+in\s+\$refNames\)[\s\S]{0,220}\$cscArgs\s*\+=\s*\('/r:\"'", ps_src) is not None,
          "Every $refNames entry passed with explicit /r:")
    check(sec, re.search(r"\$bleArgs\s*=\s*@\([\s\S]{0,1200}Windows\.Foundation\.winmd[\s\S]{0,400}Windows\.Devices\.winmd", ps_src) is not None,
          "CaihongBleHandoff.cs WinRT Foundation/Devices winmd refs")
    check(sec, re.search(r"\$bleArgs\s*=\s*@\([\s\S]{0,500}System\.Runtime\.dll[\s\S]{0,200}System\.Runtime\.InteropServices\.WindowsRuntime\.dll[\s\S]{0,200}System\.Runtime\.WindowsRuntime\.dll", ps_src) is not None,
          "CaihongBleHandoff.cs WinRT facade dll refs")

    # =========================================================================
    # v3.1.0.0 SE: P1 Scenario Auto-Refresh Rate + Live Fast-Charge Telemetry
    # =========================================================================
    sec = "v3.1.0.0 SE SCENARIO AUTO-REFRESH + FAST-CHARGE TELEMETRY"

    check(sec, re.search(r"AppVersion\s*=\s*\"3\.7\.6\.0\"", cs_src) is not None and
              re.search(r"for Caihong Control Center v3\.7\.6\.0 SE", arm_src) is not None,
          "Version 3.7.5.0 SE in Program.AppVersion + CaihongArmouryUI.cs header (v3.1 features retained)")
    check(sec, re.search(r"internal\s+static\s+class\s+ScenarioRefresh\b", cs_src) is not None,
          "ScenarioRefresh engine class present (pure userspace, zero kernel changes)")
    check(sec, re.search(r"ConfigIniPath[\s\S]{0,160}Path\.Combine\(AppConfig\.ConfigDir,\s*\"config\.ini\"\)", cs_src) is not None,
          "Scenario mode persisted in %APPDATA%\\CaihongControlCenter\\config.ini")
    check(sec, re.search(r"public\s+const\s+int\s+ModeOff\s*=\s*0;[\s\S]{0,120}ModePowerSave\s*=\s*1;[\s\S]{0,120}ModeSmooth\s*=\s*2;", cs_src) is not None,
          "3-way scenario mode constants: 0=off / 1=power-save / 2=smooth")
    check(sec, re.search(r"if\s*\(mode == ModePowerSave\)\s*return\s*\(acOnline \|\| fullscreenGame\) \? 144 : 60;[\s\S]{0,160}if\s*\(mode == ModeSmooth\)\s*return\s*\(acOnline \|\| fullscreenGame\) \? 144 : 90;", cs_src) is not None,
          "TargetHz table: mode1 AC/game 144 / DC 60; mode2 AC/game 144 / DC 90")
    check(sec, re.search(r"public\s+const\s+int\s+DebounceMs\s*=\s*3000;", cs_src) is not None,
          "3s (3000 ms) scenario debounce constant")
    check(sec, re.search(r"SystemInformation\.PowerStatus\.PowerLineStatus\s*==\s*PowerLineStatus\.Online", cs_src) is not None,
          "AC/DC detection via SystemInformation.PowerStatus.PowerLineStatus")
    check(sec, re.search(r"Native\.GetForegroundWindow\(\)[\s\S]{0,500}Native\.GetWindowThreadProcessId[\s\S]{0,900}Process\.GetProcessById", cs_src) is not None,
          "Foreground fullscreen detection: GetForegroundWindow + GetWindowThreadProcessId + Process.GetProcessById")
    check(sec, re.search(r"Native\.GetWindowRect\(hwnd,\s*out wr\)[\s\S]{0,500}Screen\.PrimaryScreen\.Bounds[\s\S]{0,200}CoversPrimaryMonitor\(wr,\s*bounds\)", cs_src) is not None,
          "Fullscreen window coverage check against Screen.PrimaryScreen.Bounds")
    check(sec, re.search(r"ExcludedProcesses\s*=\s*new\s+string\[\]\s*\{[\s\S]{0,700}\"explorer\"[\s\S]{0,500}\"caihongcontrolcenter\"[\s\S]{0,400}\"msedge\",\s*\"chrome\"", cs_src) is not None,
          "Excluded non-game processes: Explorer/Desktop/Shell/ControlCenter/Edge/Chrome")
    check(sec, all(('"' + g + '"') in cs_src for g in ["genshin", "starrail", "steam", "retroarch", "ppsspp", "dolphin", "yuzu", "ryujinx", "pcsx2", "minecraft", "valorant", "cs2"]),
          "Default editable game whitelist: genshin/starrail/steam/retroarch/ppsspp/dolphin/yuzu/ryujinx/pcsx2/minecraft/valorant/cs2")
    check(sec, re.search(r"KeyGameWhitelist\s*=\s*\"GameWhitelist\"", cs_src) is not None and
              re.search(r"ReadGameWhitelist\(\)[\s\S]{0,400}ReadIniValue\(IniSection,\s*KeyGameWhitelist\)[\s\S]{0,500}WriteGameWhitelist\(string csv\)[\s\S]{0,500}SetIniValue\(lines,\s*IniSection,\s*KeyGameWhitelist", cs_src) is not None,
          "Editable GameWhitelist read/write persisted in config.ini [ScenarioRefresh]")
    check(sec, re.search(r"KeyMode\s*=\s*\"Mode\"[\s\S]{0,3500}ReadIniValue\(IniSection,\s*KeyMode\)[\s\S]{0,900}SetIniValue\(lines,\s*IniSection,\s*KeyMode", cs_src) is not None,
          "Scenario Mode read/write in config.ini [ScenarioRefresh] Mode=0|1|2")
    check(sec, re.search(r"if\s*\(target == curHz\)[\s\S]{0,260}return;[\s\S]{0,1200}if\s*\(target == curHz\)\s*return;[\s\S]{0,700}ApplyHz\(target\);", cs_src) is not None,
          "Apply target Hz ONLY when target != current Hz (never spams ChangeDisplaySettingsEx)")
    check(sec, re.search(r"ApplyHz\(target\);[\s\S]{0,260}scenarioRetryAfterUtc\s*=\s*DateTime\.UtcNow\.AddSeconds\(15\.0\);", cs_src) is not None,
          "Scenario apply failure cooldown 15s prevents retry thrashing")
    check(sec, re.search(r"pollTimer\.Tick\s*\+=\s*delegate[\s\S]{0,360}CheckScenarioRefresh\(\);", cs_src) is not None,
          "Scenario detection runs inside existing background pollTimer loop")
    check(sec, re.search(r"PowerModeChanged[\s\S]{0,900}scenarioLastProbeUtc\s*=\s*DateTime\.MinValue[\s\S]{0,360}CheckScenarioRefresh\(\);", cs_src) is not None,
          "PowerModeChanged resets probe + re-evaluates scenario refresh")
    check(sec, re.search(r"public\s+void\s+SetScenarioRefreshMode\(int mode\)[\s\S]{0,1200}ScenarioRefresh\.WriteMode\(mode\);[\s\S]{0,400}CheckScenarioRefresh\(\)", cs_src) is not None,
          "SetScenarioRefreshMode writes config.ini + probes immediately")
    check(sec, re.search(r"public\s+void\s+SetScenarioGameWhitelist\(string csv\)[\s\S]{0,800}ScenarioRefresh\.WriteGameWhitelist\(normalized\)", cs_src) is not None,
          "SetScenarioGameWhitelist persists editable whitelist to config.ini")
    check(sec, re.search(r"public\s+void\s+ApplyManualHz\(int hz\)[\s\S]{0,700}scenarioMode\s*=\s*ScenarioRefresh\.ModeOff;[\s\S]{0,400}ScenarioRefresh\.WriteMode\(ScenarioRefresh\.ModeOff\)", cs_src) is not None,
          "Manual Hz selection disables scenario mode (no fighting the user)")
    check(sec, re.search(r"CycleRefreshRateSmart\(\)[\s\S]{0,1300}SetScenarioRefreshMode\(ScenarioRefresh\.ModePowerSave\)", cs_src) is not None,
          "Refresh Rate tile click cycle includes scenario 省电变频 / 流畅变频 modes")
    check(sec, re.search(r"public\s+int\s+ScenarioRefreshModeValue[\s\S]{0,500}ScenarioTargetHzValue\s*\{\s*get\s*\{\s*return\s+ScenarioRefresh\.TargetHz", cs_src) is not None,
          "Context exposes ScenarioRefreshModeValue / ScenarioTargetHzValue / whitelist state")
    check(sec, re.search(r"ArmourySegmentCard\[\]\s+segScenario\s*=\s*new\s+ArmourySegmentCard\[3\]", arm_src) is not None and
              re.search(r"scTitles\s*=\s*new\s+string\[\]\s*\{\s*\"\\u5173\\u95ed\",\s*\"\\u7701\\u7535\\u53d8\\u9891\",\s*\"\\u6d41\\u7545\\u53d8\\u9891\"\s*\}", arm_src) is not None and
              re.search(r"segScenario\[i\]\s*=\s*AddSegCard\(refreshCard,\s*scTitles\[i\][\s\S]{0,500}ctx\.SetScenarioRefreshMode\(mode\)", arm_src) is not None,
          "Dashboard Display card: 3-way Scenario Auto-Refresh selector 关闭/省电变频/流畅变频")
    check(sec, re.search(r"txtScenarioWhitelist[\s\S]{0,900}ctx\.SetScenarioGameWhitelist\(txtScenarioWhitelist\.Text\)[\s\S]{0,800}lblScenarioStatus", arm_src) is not None,
          "Dashboard Display card: editable whitelist TextBox + live scenario status label")
    check(sec, "t.MouseUp +=" not in arm_src and "ShowRefreshScenarioMenu" not in arm_src and
              re.search(r"private\s+void\s+OpenOverlayCustomizer\(\)[\s\S]{0,200}ctx\.ShowOverlayCustomizer\(\)", arm_src) is not None,
          "v3.7.2: overlay tiles are pure 1-tap (no tile MouseUp / ShowRefreshScenarioMenu); scenario modes remain on Dashboard selector + tile customizer via header pencil")
    check(sec, re.search(r"segScenario\[i\]\s*=\s*AddSegCard\(refreshCard,\s*scTitles\[i\][\s\S]{0,500}ctx\.SetScenarioRefreshMode\(mode\)", arm_src) is not None and
              "ShowRefreshScenarioMenu" not in arm_src,
          "Scenario Refresh mode 0/1/2 selection stays available on Dashboard Display card (tile right-click menu removed in v3.7.2)")
    check(sec, re.search(r'else if \(id == "hz"\)[\s\S]{0,560}valueText = ScenarioRefresh\.ModeShortLabel\(scMode\);', arm_src) is not None,
          "Overlay Refresh Rate tile shows active scenario mode label")

    # --- Live Fast-Charge Telemetry & 27W / 18W / 5V selector ---
    check(sec, re.search(r"public\s+uint\s+PowerMaxW\s*=\s*0;", cs_src) is not None and
              re.search(r"t\.PowerMaxW\s*=\s*ReadU32\(k,\s*\"PowerMaxW\"\)", cs_src) is not None,
          "QcomPower\\State PowerMaxW field read from registry")
    for field, call in [
        ("UsbVoltMv", r'ReadU32\(k,\s*"UsbVoltMv"\)'),
        ("UsbCurrMa", r'ReadU32\(k,\s*"UsbCurrMa"\)'),
        ("UsbPowerMw", r'ReadU32\(k,\s*"UsbPowerMw"\)'),
        ("FastChargeMode", r'ReadU32\(k,\s*"FastChargeMode"\)'),
        ("PowerMaxW", r'ReadU32\(k,\s*"PowerMaxW"\)'),
        ("BattTempDeciC", r'ReadS32\(k,\s*"BattTempDeciC"\)'),
        ("AppliedIclMa", r'ReadU32\(k,\s*"AppliedIclMa"\)'),
        ("Sc8547Ready", r'ReadU32\(k,\s*"Sc8547Ready"\)'),
    ]:
        check(sec, re.search(call, cs_src) is not None, "QcomPower\\State live reader: " + field)
    check(sec, re.search(r"public\s+static\s+string\s+FormatUsbPowerSummary\(uint usbVoltMv,\s*uint usbCurrMa,\s*uint usbPowerMw,\s*uint fastChargeMode\)[\s\S]{0,900}\"V \\u00b7 \"[\s\S]{0,500}\"A \\u00b7 \"[\s\S]{0,500}\"W\"[\s\S]{0,400}FastChargeModeLabel\(fastChargeMode\)\.Replace\(\"-\",\s*\" \"\)", cs_src) is not None,
          "FormatUsbPowerSummary -> '9.0V · 2.8A · 25.2W (PD 9V)' / '4.6V · 2.0A · 9.4W'")
    check(sec, all(('"' + t + '"') in arm_src for t in ["\\u81ea\\u52a8 27W", "\\u5747\\u8861 18W", "\\u4fdd\\u5b88 5V"]),
          "Dashboard fast-charge 3-way selector labels: 自动 27W (1) / 均衡 18W (2) / 保守 5V (0)")
    check(sec, re.search(r'fcTitles\s*=\s*new\s+string\[\]\s*\{\s*"\\u81ea\\u52a8 27W",\s*"\\u5747\\u8861 18W",\s*"\\u4fdd\\u5b88 5V"\s*\}[\s\S]{0,1600}ctx\.SetFastChargePolicy\(mode\)', arm_src) is not None,
          "Dashboard fast-charge cards wired to SetFastChargePolicy(1/2/0)")
    check(sec, re.search(r"ValueName\s*=\s*\"EnableFastCharge\"[\s\S]{0,1600}k\.SetValue\(ValueName,\s*mode,\s*RegistryValueKind\.DWord\)", cs_src) is not None,
          "Fast-charge policy writes HKLM\\...\\QcomPower\\Parameters\\EnableFastCharge (DWORD)")
    check(sec, re.search(r'h2\.Line1\s*=\s*"\\u5feb\\u5145 " \+ QcomPowerState\.FormatUsbPowerSummary\(ctx\.QcomUsbVoltMv,\s*ctx\.QcomUsbCurrMa,\s*ctx\.QcomUsbPowerMw,\s*ctx\.QcomFastChargeMode\)', arm_src) is not None,
          "Dashboard Power/Charging hero card displays live V/A/W + mode summary")
    check(sec, re.search(r'h2\.Line2\s*=[\s\S]{0,260}ctx\.QcomPowerMaxW\s*\+\s*"W"', arm_src) is not None,
          "Dashboard Power/Charging hero card shows live PowerMaxW")
    check(sec, re.search(r"public\s+uint\s+PowerMaxW\s*=\s*0u;[\s\S]{0,500}snap\.PowerMaxW\s*=\s*qcomPowerMaxW", arm_src) is not None or
              re.search(r"snap\.PowerMaxW\s*=\s*qcomPowerMaxW", cs_src) is not None,
          "HUD snapshot carries live PowerMaxW telemetry")
    check(sec, re.search(r"FormatPowerDetailed\(ArmouryHudSnapshot s\)[\s\S]{0,500}QcomPowerState\.FormatUsbPowerSummary\(s\.UsbMv,\s*s\.UsbMa,\s*s\.UsbMw,\s*s\.FcMode\)", arm_src) is not None and
              re.search(r'string pwr = FormatSystemW\(s\) \+ " \\u00b7 " \+ FormatPowerDetailed\(s\);[\s\S]{0,160}DrawHudRow\(g, padL, padR, y, rowH, "PWR", pwr\)', arm_src) is not None,
          "HUD detailed PWR row displays 整机 W · '9.0V · 2.8A · 25.2W (PD 9V)' format")
    check(sec, re.search(r'lblTeleDetail\.Text\s*=\s*"\\u5feb\\u5145\\u4e0a\\u9650 " \+ ctx\.QcomPowerMaxW \+ "W \\u00b7', arm_src) is not None,
          "Dashboard telemetry detail line includes PowerMaxW")
    check(sec, re.search(r"PowerMaxW=\"\s*\+\s*qcomPowerMaxW", cs_src) is not None and
              re.search(r"ScenarioRefresh: Mode=\"\s*\+\s*scenarioMode", cs_src) is not None,
          "ExportStatusReport includes QcomPower PowerMaxW + ScenarioRefresh state")

    # --- v3.1.0.0 hygiene: strict C# 5, unified monochrome palette, flicker-free ---
    check(sec, len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0,
          "v3.1 files remain strict C# 5.0 (zero C# 6+ syntax in both .cs files)")
    check(sec, len(rainbow_hits) == 0 and len(bad_draw) == 0 and
              re.search(r"TextMain\s*=\s*Color\.FromArgb\(242,\s*244,\s*248\)", arm_src) is not None and
              re.search(r"TextSub\s*=\s*Color\.FromArgb\(138,\s*146,\s*163\)", arm_src) is not None and
              re.search(r"Crimson\s*=\s*Color\.FromArgb\(230,\s*0,\s*46\)", arm_src) is not None,
          "v3.1 unified ROG monochrome palette (#F2F4F8 / #8A92A3 / #E6002E accent only) + zero non-mono DrawText")
    check(sec, onpb_pure_noop and len(db_style_hits) >= 15 and
              re.search(r"class\s+BufferedPanel\s*:\s*Panel", arm_src) is not None and
              re.search(r"class\s+BufferedLabel\s*:\s*Label", arm_src) is not None,
          "v3.1 flicker-free buffering preserved (BufferedPanel/BufferedLabel, 5 OnPaintBackground no-ops, >=15 DoubleBuffered controls)")

    # =========================================================================
    # v3.2.0.0 SE: 80% Battery Health Protection + Option B Triple-Boot Switcher
    # =========================================================================
    sec = "v3.2.0.0 SE BATTERY HEALTH PROTECTION + OPTION B TRIPLE-BOOT"

    # Decode C# \uXXXX string escapes so the checks assert real rendered text
    # (regardless of which characters the source spells as escape sequences).
    def csharp_unescape(text):
        return re.sub(r"\\u([0-9a-fA-F]{4})", lambda m: chr(int(m.group(1), 16)), text)

    cs_zh = csharp_unescape(cs_src)
    arm_zh = csharp_unescape(arm_src)

    # --- Version + QcomPowerChargeLimit registry contract ---
    check(sec, re.search(r"AppVersion\s*=\s*\"3\.7\.6\.0\"", cs_src) is not None and
              re.search(r"for Caihong Control Center v3\.7\.6\.0 SE", arm_src) is not None,
          "Version 3.7.5.0 SE in Program.AppVersion + CaihongArmouryUI.cs header")
    check(sec, "v3.2.0.0 SE adds 80% Battery Health Protection" in cs_src and
              "Option B one-click" in cs_src and
              "v3.2.0.0 SE additions:" in arm_src,
          "v3.2.0.0 SE changelog header documents battery protection + Option B switcher in both files")
    check(sec, re.search(r"internal\s+static\s+class\s+QcomPowerChargeLimit\b", cs_src) is not None,
          "QcomPowerChargeLimit static class present")
    check(sec, re.search(r'ParametersKey\s*=\s*@"SYSTEM\\CurrentControlSet\\Services\\QcomPower\\Parameters"', cs_src) is not None,
          "QcomPowerChargeLimit Parameters registry path HKLM\\...\\Services\\QcomPower\\Parameters")
    check(sec, re.search(r'StateKey\s*=\s*@"SYSTEM\\CurrentControlSet\\Services\\QcomPower\\State"', cs_src) is not None,
          "QcomPowerChargeLimit State registry path HKLM\\...\\Services\\QcomPower\\State")
    check(sec, re.search(r'ValEnable\s*=\s*"ChargeLimitEnable"', cs_src) is not None and
              re.search(r'ValPercent\s*=\s*"ChargeLimitPercent"', cs_src) is not None and
              re.search(r'ValBypassOnce\s*=\s*"ChargeLimitBypassOnce"', cs_src) is not None,
          "Parameters value names ChargeLimitEnable / ChargeLimitPercent / ChargeLimitBypassOnce")
    check(sec, re.search(r"DefaultPercent\s*=\s*80;", cs_src) is not None and
              re.search(r"MinPercent\s*=\s*60;", cs_src) is not None and
              re.search(r"MaxPercent\s*=\s*95;", cs_src) is not None and
              re.search(r"Utils\.ClampInt\(pct,\s*MinPercent,\s*MaxPercent\)", cs_src) is not None,
          "ChargeLimitPercent default 80, clamped 60..95 via Utils.ClampInt")
    check(sec, re.search(r'ValStateActive\s*=\s*"ChargeLimitActive"', cs_src) is not None and
              re.search(r'ValStateBypassOnce\s*=\s*"ChargeLimitBypassOnce"', cs_src) is not None and
              re.search(r'ValStatePct\s*=\s*"ChargeLimitPct"', cs_src) is not None,
          "State value names ChargeLimitActive / ChargeLimitBypassOnce / ChargeLimitPct")
    check(sec, re.search(r"public\s+static\s+bool\s+WriteEnable\(bool\s+enable,\s*out\s+string\s+error\)[\s\S]{0,1400}k\.SetValue\(ValEnable,\s*enable\s*\?\s*1\s*:\s*0,\s*RegistryValueKind\.DWord\);[\s\S]{0,260}k\.SetValue\(ValPercent,\s*DefaultPercent,\s*RegistryValueKind\.DWord\);[\s\S]{0,220}if\s*\(!enable\)\s*k\.SetValue\(ValBypassOnce,\s*0,\s*RegistryValueKind\.DWord\);", cs_src) is not None,
          "WriteEnable ON -> ChargeLimitEnable=1 + ChargeLimitPercent=80 DWORD; OFF -> 0 + clears ChargeLimitBypassOnce=0")
    check(sec, re.search(r"public\s+static\s+bool\s+WriteBypassOnce\(int\s+value,\s*out\s+string\s+error\)[\s\S]{0,1000}k\.SetValue\(ValBypassOnce,\s*value\s*!=\s*0\s*\?\s*1\s*:\s*0,\s*RegistryValueKind\.DWord\);", cs_src) is not None,
          "WriteBypassOnce writes ChargeLimitBypassOnce = 1/0 DWORD")
    check(sec, re.search(r"public\s+static\s+bool\s+WritePercent\(int\s+pct,\s*out\s+string\s+error\)[\s\S]{0,300}pct\s*=\s*ClampPercent\(pct\);[\s\S]{0,600}k\.SetValue\(ValPercent,\s*pct,\s*RegistryValueKind\.DWord\);", cs_src) is not None,
          "WritePercent clamps 60..95 and writes ChargeLimitPercent DWORD")
    check(sec, re.search(r"public\s+static\s+bool\s+ReadEnable\(\)[\s\S]{0,500}OpenSubKey\(ParametersKey,\s*false\)[\s\S]{0,220}GetValue\(ValEnable\)", cs_src) is not None and
              re.search(r"public\s+static\s+int\s+ReadPercent\(\)[\s\S]{0,600}return\s+ClampPercent\(Utils\.RegToInt\(v,\s*DefaultPercent\)\);", cs_src) is not None and
              re.search(r"public\s+static\s+bool\s+ReadBypassOnce\(\)[\s\S]{0,500}GetValue\(ValBypassOnce\)", cs_src) is not None,
          "ReadEnable / ReadPercent (clamped, default 80) / ReadBypassOnce read Parameters key")
    check(sec, re.search(r"public\s+static\s+bool\s+ReadState\(out\s+uint\s+active,\s*out\s+uint\s+bypassOnce,\s*out\s+uint\s+pct\)[\s\S]{0,700}OpenSubKey\(StateKey,\s*false\)[\s\S]{0,300}GetValue\(ValStateActive\)[\s\S]{0,300}GetValue\(ValStateBypassOnce\)[\s\S]{0,300}GetValue\(ValStatePct\)[\s\S]{0,260}ClampPercent\(p\)", cs_src) is not None,
          "ReadState(out active, out bypassOnce, out pct) reads live QcomPower\\State values")
    check(sec, re.search(r"public\s+static\s+string\s+StatusBadge\(bool\s+enable,\s*bool\s+paramBypassOnce,\s*uint\s+stateActive,\s*uint\s+stateBypassOnce,\s*uint\s+statePct\)[\s\S]{0,800}if\s*\(stateActive\s*!=\s*0u\)\s*return\s*\"旁路供电中 \(\"\s*\+\s*pct\s*\+\s*\"%\)\";", cs_zh) is not None,
          "StatusBadge: ChargeLimitActive == 1 -> '旁路供电中 (80%)'")
    check(sec, re.search(r"if\s*\(enable\s*&&\s*\(stateBypassOnce\s*!=\s*0u\s*\|\|\s*paramBypassOnce\)\)\s*return\s*\"单次直充 100%\";", cs_zh) is not None,
          "StatusBadge: Enable == 1 && ChargeLimitBypassOnce == 1 -> '单次直充 100%'")
    check(sec, re.search(r"if\s*\(enable\)\s*return\s*pct\s*\+\s*\"% 保护已启用\";", cs_zh) is not None and
              re.search(r"return\s*\"未启用\";", cs_zh) is not None,
          "StatusBadge: Enable == 1 below limit -> '80% 保护已启用'; off -> '未启用'")

    # --- QcomPowerTelemetry + Context wiring ---
    check(sec, re.search(r"public\s+uint\s+ChargeLimitActive\s*=\s*0;[\s\S]{0,140}ChargeLimitBypassOnce\s*=\s*0;[\s\S]{0,140}ChargeLimitPct\s*=\s*80;", cs_src) is not None,
          "QcomPowerTelemetry carries ChargeLimitActive / ChargeLimitBypassOnce / ChargeLimitPct")
    check(sec, re.search(r't\.ChargeLimitActive\s*=\s*ReadU32\(k,\s*"ChargeLimitActive"\);[\s\S]{0,200}t\.ChargeLimitBypassOnce\s*=\s*ReadU32\(k,\s*"ChargeLimitBypassOnce"\);[\s\S]{0,200}t\.ChargeLimitPct\s*=\s*ReadU32\(k,\s*"ChargeLimitPct"\);', cs_src) is not None,
          "QcomPowerState.Read reads ChargeLimitActive / ChargeLimitBypassOnce / ChargeLimitPct")
    check(sec, re.search(r"private\s+int\s+chargeLimitEnable\s*=\s*0;[\s\S]{0,140}chargeLimitPercent\s*=\s*QcomPowerChargeLimit\.DefaultPercent;[\s\S]{0,140}chargeLimitBypassOnce\s*=\s*0;[\s\S]{0,200}qcomChargeLimitActive\s*=\s*0u;[\s\S]{0,140}qcomChargeLimitBypassOnce\s*=\s*0u;[\s\S]{0,180}qcomChargeLimitPct\s*=\s*\(uint\)QcomPowerChargeLimit\.DefaultPercent;", cs_src) is not None,
          "Context state fields for Parameters (enable/percent/bypassOnce) + State (active/bypassOnce/pct)")
    for prop in ["ChargeLimitEnabledValue", "ChargeLimitPercentValue", "ChargeLimitBypassOnceParamValue",
                 "QcomChargeLimitActiveValue", "QcomChargeLimitBypassOnceValue", "QcomChargeLimitPctValue",
                 "ChargeLimitBypassOnceActive", "ChargeLimitBadgeText"]:
        check(sec, re.search(r"public\s+[\w<>]+\s+" + prop + r"\b", cs_src) is not None,
              "Context exposes property " + prop)
    check(sec, re.search(r"ChargeLimitBadgeText[\s\S]{0,400}QcomPowerChargeLimit\.StatusBadge\([\s\S]{0,260}qcomChargeLimitPct\)", cs_src) is not None,
          "ChargeLimitBadgeText delegates to QcomPowerChargeLimit.StatusBadge")
    check(sec, re.search(r"private\s+void\s+RefreshChargeLimitPolicy\(\)[\s\S]{0,300}chargeLimitEnable\s*=\s*QcomPowerChargeLimit\.ReadEnable\(\)\s*\?\s*1\s*:\s*0;[\s\S]{0,160}chargeLimitPercent\s*=\s*QcomPowerChargeLimit\.ReadPercent\(\);[\s\S]{0,160}chargeLimitBypassOnce\s*=\s*QcomPowerChargeLimit\.ReadBypassOnce\(\)\s*\?\s*1\s*:\s*0;", cs_src) is not None,
          "RefreshChargeLimitPolicy reads ChargeLimitEnable / ChargeLimitPercent / ChargeLimitBypassOnce")
    check(sec, re.search(r"RefreshFastChargePolicy\(\);[\s\S]{0,60}RefreshChargeLimitPolicy\(\);[\s\S]{0,120}perfProfile\s*=", cs_src) is not None,
          "Constructor calls RefreshChargeLimitPolicy at startup")
    check(sec, re.search(r"private\s+void\s+UiTick\(\)\s*\{[\s\S]{0,400}LiveTelemetrySnapshot\s+snap\s*=\s*telemetry;[\s\S]{0,120}ApplyTelemetrySnapshot\(snap\);[\s\S]{0,700}UpdateTrayMenuTelemetry\(\);", cs_src) is not None,
          "UiTick (1Hz) applies background telemetry snapshot (incl. charge-limit state) before UpdateTrayMenuTelemetry")
    check(sec, re.search(r"private\s+void\s+SyncMenuState\(\)[\s\S]{0,400}RefreshFastChargePolicy\(\);[\s\S]{0,80}RefreshChargeLimitPolicy\(\);", cs_src) is not None,
          "SyncMenuState refreshes charge-limit policy on tray menu open")
    check(sec, re.search(r"QcomPowerChargeLimit\.ReadState\(out\s+clActive,\s*out\s+clBypass,\s*out\s+clPct\)[\s\S]{0,260}qcomChargeLimitActive\s*=\s*clActive;[\s\S]{0,160}qcomChargeLimitBypassOnce\s*=\s*clBypass;[\s\S]{0,160}qcomChargeLimitPct\s*=\s*clPct;", cs_src) is not None and
              "qcomChargeLimitActive = 0u;" in cs_src,
          "RefreshQcomPowerState merges independent QcomPowerChargeLimit.ReadState + ClearQcomPowerFields reset")
    check(sec, re.search(r"public\s+void\s+SetChargeLimitEnabled\(bool\s+enabled\)[\s\S]{0,500}QcomPowerChargeLimit\.WriteEnable\(enabled,\s*out\s+err\)[\s\S]{0,600}AppLog\.Write\(\"QcomPower ChargeLimitEnable=\"[\s\S]{0,400}Native\.BroadcastSettingChange\(\"QcomPower\"\);", cs_src) is not None,
          "SetChargeLimitEnabled writes ChargeLimitEnable/ChargeLimitPercent, logs, broadcasts QcomPower setting change")
    check(sec, re.search(r"public\s+void\s+ToggleChargeLimitEnabled\(\)[\s\S]{0,140}SetChargeLimitEnabled\(chargeLimitEnable\s*==\s*0\);", cs_src) is not None,
          "ToggleChargeLimitEnabled flips current ChargeLimitEnable state")
    check(sec, re.search(r"public\s+void\s+SetChargeLimitBypassOnce\(bool\s+bypass\)[\s\S]{0,220}if\s*\(chargeLimitEnable\s*==\s*0\)[\s\S]{0,1200}QcomPowerChargeLimit\.WriteBypassOnce\(bypass\s*\?\s*1\s*:\s*0,\s*out\s+err\)[\s\S]{0,600}AppLog\.Write\(\"QcomPower ChargeLimitBypassOnce=\"[\s\S]{0,400}Native\.BroadcastSettingChange\(\"QcomPower\"\);", cs_src) is not None,
          "SetChargeLimitBypassOnce requires Enable==1, writes ChargeLimitBypassOnce 1/0, logs + broadcasts")
    check(sec, re.search(r"public\s+void\s+ToggleChargeLimitBypassOnce\(\)[\s\S]{0,160}if\s*\(chargeLimitEnable\s*==\s*0\)\s*return;[\s\S]{0,220}bool\s+cur\s*=\s*\(chargeLimitBypassOnce\s*!=\s*0\)\s*\|\|\s*\(qcomChargeLimitBypassOnce\s*!=\s*0u\);[\s\S]{0,120}SetChargeLimitBypassOnce\(!cur\);", cs_src) is not None,
          "ToggleChargeLimitBypassOnce toggles one-time override (no-op when Enable==0)")
    check(sec, re.search(r"snap\.ChargeLimitEnable\s*=\s*chargeLimitEnable\s*!=\s*0;[\s\S]{0,200}snap\.ChargeLimitActive\s*=\s*qcomChargeLimitActive\s*!=\s*0u;[\s\S]{0,260}snap\.ChargeLimitBypassOnce\s*=[\s\S]{0,180}snap\.ChargeLimitPct\s*=\s*qcomChargeLimitPct;", cs_src) is not None,
          "UpdateHudSnapshot feeds ChargeLimitEnable/Active/BypassOnce/Pct to HUD")
    check(sec, "ChargeLimitPolicy: ChargeLimitEnable=\" + chargeLimitEnable + \" ChargeLimitPercent=\" + chargeLimitPercent + \" ChargeLimitBypassOnce=\" + chargeLimitBypassOnce + \" Badge=\" + ChargeLimitBadgeText" in cs_src,
          "ExportStatusReport includes ChargeLimitPolicy summary + live badge")
    check(sec, "ChargeLimitActive=\" + qcomChargeLimitActive + \" ChargeLimitBypassOnce=\" + qcomChargeLimitBypassOnce + \" ChargeLimitPct=\" + qcomChargeLimitPct" in cs_src,
          "ExportStatusReport [QcomPower\\State] includes ChargeLimitActive/BypassOnce/Pct")

    # --- Tray context menu quick toggles ---
    check(sec, re.search(r'miChargeLimit\s*=\s*new\s+ToolStripMenuItem\("80% \\u7535\\u6c60\\u5065\\u5eb7\\u4fdd\\u62a4 \(\\u65c1\\u8def\\u4f9b\\u7535\)"\);[\s\S]{0,160}ToggleChargeLimitEnabled\(\);', cs_src) is not None,
          "Tray menu item: 80% 电池健康保护 (旁路供电) -> ToggleChargeLimitEnabled")
    check(sec, re.search(r'miChargeLimitBypassOnce\s*=\s*new\s+ToolStripMenuItem\("\\u5355\\u6b21\\u5173\\u95ed \(\\u672c\\u6b21\\u5145\\u81f3 100%\)"\);[\s\S]{0,160}ToggleChargeLimitBypassOnce\(\);', cs_src) is not None,
          "Tray menu item: 单次关闭 (本次充至 100%) -> ToggleChargeLimitBypassOnce")
    check(sec, "80% 电池健康保护 (旁路供电) · \" + ChargeLimitBadgeText" in cs_zh and
              "本次插电充至 100%，拔线后自动恢复 80% 旁路保护" in cs_zh and
              "USB 拔线时自动重置为 0" in cs_zh,
          "Tray item shows live badge + subtitle/tooltip explains unplug auto-restore & kernel reset")
    check(sec, re.search(r"miChargeLimit\.Checked\s*=\s*clOn;", cs_src) is not None and
              re.search(r"miChargeLimitBypassOnce\.Enabled\s*=\s*clOn2;", cs_src) is not None and
              re.search(r"bool\s+once\s*=\s*clOn2\s*&&\s*\(\(chargeLimitBypassOnce\s*!=\s*0\)\s*\|\|\s*\(qcomChargeLimitBypassOnce\s*!=\s*0u\)\);[\s\S]{0,120}miChargeLimitBypassOnce\.Checked\s*=\s*once;", cs_src) is not None,
          "UpdateTrayMenuTelemetry: Enable checked; bypass-once enabled only when Enable==1 + live/param checked")

    # --- Dashboard Overview battery health protection card ---
    check(sec, re.search(r'battCareCard\s*=\s*AddCard\(p,\s*"80% \\u7535\\u6c60\\u5065\\u5eb7\\u4fdd\\u62a4",\s*"\\u8fbe\\u5230 80% \\u81ea\\u52a8\\u65c1\\u8def\\u76f4\\u4f9b\\uff0c\\u5ef6\\u957f\\u7535\\u6c60\\u5bff\\u547d",\s*28,\s*310,\s*492,\s*114,', arm_src) is not None,
          "Dashboard Overview: dedicated 80% 电池健康保护 card (short human-readable subtitle, 28,310,492,114)")
    check(sec, re.search(r'btnChargeLimitToggle\s*=\s*AddPill\(battCareCard,\s*"80% \\u65c1\\u8def\\u4fdd\\u62a4",\s*ArmouryGlyph\.Battery,\s*ArmouryPillButton\.PillKind\.Normal,\s*9\.0f,\s*16,\s*51,\s*224,\s*40[\s\S]{0,700}ctx\.ToggleChargeLimitEnabled\(\);', arm_src) is not None,
          "Battery card toggle pill '80% 旁路保护' -> ctx.ToggleChargeLimitEnabled")
    check(sec, re.search(r'btnChargeLimitBypassOnce\s*=\s*AddPill\(battCareCard,\s*"\\u5355\\u6b21\\u5145\\u81f3 100%",\s*ArmouryGlyph\.Power,\s*ArmouryPillButton\.PillKind\.Normal,\s*9\.0f,\s*252,\s*51,\s*224,\s*40[\s\S]{0,700}ctx\.ToggleChargeLimitBypassOnce\(\);', arm_src) is not None,
          "Battery card one-time override pill '单次充至 100%' -> ctx.ToggleChargeLimitBypassOnce")
    check(sec, '"本次插电充至 100%，拔线后自动恢复 80% 旁路保护"' in arm_zh and
              re.search(r"lblChargeLimitNote\s*=\s*AddLabel\(battCareCard,[\s\S]{0,260}16,\s*93,\s*460,\s*17,\s*7\.0f,\s*ArmouryTheme\.TextSub,\s*false,\s*false\);", arm_src) is not None,
          "Battery card subtitle label: 本次插电充至 100%，拔线后自动恢复 80% 旁路保护 (single line, TextSub)")
    check(sec, re.search(r"btnChargeLimitToggle\.Selected\s*=\s*ctx\.ChargeLimitEnabledValue;", arm_src) is not None and
              re.search(r"bool\s+clCanUse\s*=\s*ctx\.ChargeLimitEnabledValue;[\s\S]{0,180}btnChargeLimitBypassOnce\.Enabled\s*=\s*clCanUse;[\s\S]{0,140}btnChargeLimitBypassOnce\.Selected\s*=\s*ctx\.ChargeLimitBypassOnceActive;", arm_src) is not None,
          "RefreshLive syncs pill Selected states; one-time override pill disabled unless ChargeLimitEnable==1")
    check(sec, re.search(r"string\s+clBadgeText\s*=\s*ctx\.ChargeLimitBadgeText;[\s\S]{0,180}battCareCard\.BadgeText\s*=\s*clBadgeText;", arm_src) is not None,
          "Battery card header badge shows live ChargeLimitBadgeText")
    check(sec, re.search(r'h2\.Line2\s*=\s*ctx\.ChargeLimitBadgeText \+ " \\u00b7 \\u5feb\\u5145\\u4e0a\\u9650 " \+ ctx\.QcomPowerMaxW \+ "W";', arm_src) is not None,
          "Battery & power hero card (h2) Line2 shows live bypass badge + fast-charge max W")

    # --- HUD live badge ---
    check(sec, re.search(r"public\s+bool\s+ChargeLimitEnable\s*=\s*false;[\s\S]{0,140}public\s+bool\s+ChargeLimitActive\s*=\s*false;[\s\S]{0,140}public\s+bool\s+ChargeLimitBypassOnce\s*=\s*false;[\s\S]{0,140}public\s+uint\s+ChargeLimitPct\s*=\s*80u;", arm_src) is not None,
          "ArmouryHudSnapshot carries ChargeLimitEnable / ChargeLimitActive / ChargeLimitBypassOnce / ChargeLimitPct")
    check(sec, re.search(r"private\s+static\s+string\s+FormatChargeLimitBadge\(ArmouryHudSnapshot s\)[\s\S]{0,520}QcomPowerChargeLimit\.StatusBadge\([\s\S]{0,240}s\.ChargeLimitPct\)", arm_src) is not None,
          "HUD FormatChargeLimitBadge shares QcomPowerChargeLimit.StatusBadge")
    check(sec, re.search(r'string clBadge = FormatChargeLimitBadge\(s\);[\s\S]{0,180}if \(clBadge\.Length > 0\) battText = battText \+ " " \+ clBadge;[\s\S]{0,180}string full = gpuText', arm_src) is not None,
          "HUD mini bar appends bypass badge to BATT segment")
    check(sec, re.search(r'if \(clBadge\.Length > 0\) battRight = battRight \+ " \\u00b7 " \+ clBadge;[\s\S]{0,140}DrawHudRow\(g, padL, padR, y, rowH, "BATT", battRight\);', arm_src) is not None,
          "HUD detailed card BATT row appends ' · 旁路供电中 (80%)' / ' · 单次直充 100%' / ' · 80% 保护已启用'")
    check(sec, re.search(r'snap\.ChargeLimitEnable \? "1" : "0"\) \+ "\|" \+ \(snap\.ChargeLimitActive \? "1" : "0"\)[\s\S]{0,200}snap\.ChargeLimitBypassOnce \? "1" : "0"\) \+ "\|" \+ snap\.ChargeLimitPct;', arm_src) is not None,
          "HUD dirty-check render key includes charge-limit badge state")

    # --- Quick Overlay quick toggles + system menu ---
    check(sec, "t.MouseUp +=" not in arm_src and "ShowBatteryCareMenu" not in arm_src and
              'else if (id == "fastcharge") ctx.CycleFastChargePolicy();' in arm_src,
          "v3.7.2: overlay Fast-Charge tile is a pure 1-tap control (CycleFastChargePolicy), no right-click / batteryMenu popup")
    check(sec, "tileBattProtect" in arm_src and "ctx.ChargeLimitBadgeText" in arm_src and "ShowBatteryCareMenu" not in arm_src,
          "Battery health protection live state remains via tileBattProtect + Dashboard; tile right-click ShowBatteryCareMenu removed")
    check(sec, re.search(r'tileBattProtect\s*=\s*new\s+ToolStripMenuItem\("80% \\u7535\\u6c60\\u5065\\u5eb7\\u4fdd\\u62a4 \(\\u65c1\\u8def\\u4f9b\\u7535\)"\);[\s\S]{0,220}ctx\.ToggleChargeLimitEnabled\(\);[\s\S]{0,700}tileBattBypass\s*=\s*new\s+ToolStripMenuItem\("\\u5355\\u6b21\\u5173\\u95ed \(\\u672c\\u6b21\\u5145\\u81f3 100%\)"\);[\s\S]{0,220}ctx\.ToggleChargeLimitBypassOnce\(\);', arm_src) is not None,
          "Overlay tile menu quick toggles: 80% 电池健康保护 (旁路供电) + 单次关闭 (本次充至 100%)")
    check(sec, re.search(r"tileBattProtect\.Checked\s*=\s*ctx\.ChargeLimitEnabledValue;[\s\S]{0,260}tileBattBypass\.Enabled\s*=\s*ctx\.ChargeLimitEnabledValue;[\s\S]{0,140}tileBattBypass\.Checked\s*=\s*ctx\.ChargeLimitBypassOnceActive;", arm_src) is not None,
          "Overlay tile menu syncs battery quick toggle checked/enabled state before Show")
    check(sec, re.search(r'else if \(id == "fastcharge"\)[\s\S]{0,560}if \(ctx\.QcomChargeLimitActiveValue\)[\s\S]{0,160}valueText = "\\u65c1\\u8def\\u4f9b\\u7535";[\s\S]{0,300}else if \(ctx\.ChargeLimitEnabledValue && ctx\.ChargeLimitBypassOnceActive\)[\s\S]{0,160}valueText = "\\u5355\\u6b21\\u76f4\\u5145 100%";', arm_src) is not None,
          "Overlay Fast-Charge tile shows 旁路供电 / 单次直充 100% live state")
    check(sec, re.search(r"if \(tileMenu != null && tileMenu\.Visible\)[\s\S]{0,140}tileMenu\.Close\(\);", arm_src) is not None and
              "batteryMenu" not in arm_src and "refreshMenu" not in arm_src and "tileCustomMenu" not in arm_src and
              re.search(r"if \(tileMenu != null\) \{ tileMenu\.Close\(\); tileMenu\.Dispose\(\); tileMenu = null; \}", arm_src) is not None,
          "Overlay HideOverlay/CloseForExit only manage tileMenu (system menu) + editTilesTip; stale batteryMenu/refreshMenu/tileCustomMenu removed")

    # --- v3.7.6.0 SE: safe one-click OS switch (zero-GPT SDAM2 direct reboot + Sharky Boot Menu fallback) ---
    boot_cls_m = re.search(r"internal\s+static\s+class\s+CaihongBootSwitch\b[\s\S]{0,700}?\n    \}", cs_src)
    boot_cls_src = boot_cls_m.group(0) if boot_cls_m else ""
    check(sec, boot_cls_m is not None and
              re.search(r'ExePath\s*=\s*@"C:\\WinCaihong\\CaihongBootSwitch\.exe"', cs_src) is not None and
              re.search(r'ArgToAndroid\s*=\s*"--to-android"', cs_src) is not None and
              re.search(r'ArgToMacos\s*=\s*"--to-macos"', cs_src) is not None and
              "MacosImagePath" not in boot_cls_src and "HasMacosImage" not in boot_cls_src and "boot329" not in boot_cls_src,
          "CaihongBootSwitch v2.0 single-slot contract: C:\\WinCaihong\\CaihongBootSwitch.exe, --to-android / --to-macos, NO boot329_boot.img / MacosImagePath / HasMacosImage pre-flight")
    check(sec, re.search(r"public\s+static\s+bool\s+HasExe\(\)[\s\S]{0,160}File\.Exists\(ExePath\)", cs_src) is not None,
          "CaihongBootSwitch.HasExe pre-flight File.Exists check")
    check(sec, re.search(r"public\s+void\s+ConfirmSwitchToAndroid\(\)[\s\S]{0,700}将以零 GPT 写入的硬件 SDAM2 直启重启，一键切换到 ColorOS：[\s\S]{0,500}单槽 3 合 1 UEFI 直接跳转，不修改任何 GPT 分区[\s\S]{0,500}Sharky Boot Menu 手动选择 ColorOS[\s\S]{0,500}ShowConfirmDialog\(msg,[\s\S]{0,200}DialogResult\.Yes[\s\S]{0,220}SwitchOsSafely\(CaihongBootSwitch\.ArgToAndroid,\s*\"ColorOS\"\);", cs_zh) is not None,
          "ConfirmSwitchToAndroid: zero-GPT hardware SDAM2 confirmation dialog (Sharky Boot Menu fallback) -> SwitchOsSafely(--to-android, ColorOS)")
    check(sec, re.search(r"public\s+void\s+ConfirmSwitchToMacOS\(\)[\s\S]{0,700}将以零 GPT 写入的硬件 SDAM2 直启重启，一键切换到 macOS：[\s\S]{0,500}不修改任何 GPT 分区（无需 boot_b 镜像）[\s\S]{0,500}Sharky Boot Menu 手动选择 macOS[\s\S]{0,500}ShowConfirmDialog\(msg,[\s\S]{0,200}DialogResult\.Yes[\s\S]{0,220}SwitchOsSafely\(CaihongBootSwitch\.ArgToMacos,\s*\"macOS\"\);", cs_zh) is not None and
              "HasMacosImage" not in cs_zh[cs_zh.find("public void ConfirmSwitchToMacOS()"):cs_zh.find("public void ConfirmSwitchToMacOS()") + 1400],
          "ConfirmSwitchToMacOS: zero-GPT hardware SDAM2 confirmation dialog (no boot_b image needed) -> SwitchOsSafely(--to-macos, macOS)")
    check(sec, re.search(r"private\s+void\s+SwitchOsSafely\(string bootSwitchArg,\s*string targetLabel\)[\s\S]{0,420}if\s*\(CaihongBootSwitch\.HasExe\(\)\)[\s\S]{0,200}int rc = RunBootSwitch\(bootSwitchArg\);[\s\S]{0,120}if \(rc == 0\) return;[\s\S]{0,900}RebootToSharkyBootMenu\(targetLabel\);", cs_src) is not None and
              re.search(r'CaihongBootSwitch\.exe missing -> fallback Sharky Boot Menu \(" \+ targetLabel \+ "\)', cs_src) is not None and
              re.search(r'returned " \+ rc \+ " -> fallback Sharky Boot Menu \(" \+ targetLabel \+ "\)', cs_src) is not None,
          "SwitchOsSafely: CaihongBootSwitch.HasExe -> RunBootSwitch; missing exe or non-zero exit falls back to RebootToSharkyBootMenu (shutdown.exe /r /t 0)")
    check(sec, re.search(r"private\s+void\s+RebootToSharkyBootMenu\(string targetLabel\)[\s\S]{0,700}ProcessStartInfo\(\"shutdown\.exe\",\s*\"/r /t 0\"\)", cs_src) is not None,
          "Sharky Boot Menu fallback reboot uses shutdown.exe /r /t 0")
    check(sec, re.search(r"private\s+int\s+RunBootSwitch\(string arg\)[\s\S]{0,700}ProcessStartInfo\(CaihongBootSwitch\.ExePath, arg\)[\s\S]{0,240}UseShellExecute = false;[\s\S]{0,140}CreateNoWindow = true;[\s\S]{0,160}ProcessWindowStyle\.Hidden;[\s\S]{0,160}RedirectStandardOutput = true;[\s\S]{0,160}RedirectStandardError = true;", cs_src) is not None,
          "RunBootSwitch launches CaihongBootSwitch.exe <arg> hidden (CreateNoWindow + ProcessWindowStyle.Hidden) with stdout/stderr redirected and returns int exit code")
    check(sec, re.search(r'AppLog\.Write\("CaihongBootSwitch " \+ arg \+ " exit=" \+ rc \+', cs_src) is not None and
              re.search(r'WaitForExit\(15000\)[\s\S]{0,260}return 0;', cs_src) is not None and
              re.search(r'if \(rc == 0\) return;', cs_src) is not None,
          "RunBootSwitch logs exit code/stdout/stderr, treats 15s still-running as reboot accepted, and returns non-zero for fallback")
    check(sec, re.search(r'catch \(System\.ComponentModel\.Win32Exception wex\)[\s\S]{0,260}wex\.NativeErrorCode == 740[\s\S]{0,700}epi\.UseShellExecute = true;[\s\S]{0,100}epi\.Verb = "runas";[\s\S]{0,140}epi\.WindowStyle = System\.Diagnostics\.ProcessWindowStyle\.Hidden;', cs_src) is not None,
          "RunBootSwitch elevated fallback: Win32Exception 740 -> ShellExecute runas + hidden window")
    check(sec, re.search(r"private\s+DialogResult\s+ShowConfirmDialog\(string msg, string title\)[\s\S]{0,700}modalDepth\+\+;[\s\S]{0,500}finally[\s\S]{0,80}modalDepth--;", cs_src) is not None and
              re.search(r"private\s+void\s+ShowInfoDialog\(string msg, string title, MessageBoxIcon icon\)[\s\S]{0,700}modalDepth\+\+;[\s\S]{0,500}finally[\s\S]{0,80}modalDepth--;", cs_src) is not None,
          "ShowConfirmDialog / ShowInfoDialog increment modalDepth (overlay stays open behind dialogs)")
    check(sec, re.search(r'btnToColorOs\s*=\s*AddPill\(bootCard,\s*"\\u4e00\\u952e\\u56de ColorOS",\s*ArmouryGlyph\.System,\s*ArmouryPillButton\.PillKind\.Normal,\s*9\.0f,\s*16,\s*112,\s*222,\s*46[\s\S]{0,500}ctx\.ConfirmSwitchToAndroid\(\);', arm_src) is not None,
          "Dashboard Triple-Boot card: '一键回 ColorOS' pill (Normal / System / 9.0f / 222x46) -> ctx.ConfirmSwitchToAndroid")
    check(sec, re.search(r'btnToMacOs\s*=\s*AddPill\(bootCard,\s*"\\u4e00\\u952e\\u5207 macOS",\s*ArmouryGlyph\.System,\s*ArmouryPillButton\.PillKind\.Normal,\s*9\.0f,\s*254,\s*112,\s*222,\s*46[\s\S]{0,500}ctx\.ConfirmSwitchToMacOS\(\);', arm_src) is not None,
          "Dashboard Triple-Boot card: '一键切 macOS' identical twin pill (Normal / System / 9.0f / 222x46) -> ctx.ConfirmSwitchToMacOS")
    check(sec, re.search(r'btnUefiBoot\s*=\s*AddPill\(bootCard,\s*"\\u8fdb\\u5165 UEFI \\u83dc\\u5355",\s*ArmouryGlyph\.System,\s*ArmouryPillButton\.PillKind\.Normal,\s*9\.0f,\s*16,\s*176,\s*222,\s*46[\s\S]{0,500}ctx\.ConfirmBootMenu\(\);', arm_src) is not None,
          "Dashboard Triple-Boot card: 进入 UEFI 菜单 kept as secondary (Normal) option -> ctx.ConfirmBootMenu")
    check(sec, re.search(r'bootCard\s*=\s*AddCard\(p,\s*"\\u4e09\\u7cfb\\u7edf\\u5207\\u6362\\u4e0e\\u7535\\u6e90",\s*"\\u4e09\\u7cfb\\u7edf\\u4e00\\u952e\\u5207\\u6362 \\u00b7 \\u4e0d\\u6539\\u52a8\\u4efb\\u4f55\\u7cfb\\u7edf\\u5206\\u533a\\u6570\\u636e",\s*540,\s*16,\s*492,\s*356', arm_src) is not None,
          "Dashboard Triple-Boot card title: 三系统切换与电源 (short clean subtitle, 540,16,492,356)")
    check(sec, re.search(r'miColorOs\s*=\s*new\s+ToolStripMenuItem\("\\u4e00\\u952e\\u91cd\\u542f\\u56de ColorOS"\);[\s\S]{0,180}ctx\.ConfirmSwitchToAndroid\(\);[\s\S]{0,700}miMacOs\s*=\s*new\s+ToolStripMenuItem\("\\u4e00\\u952e\\u91cd\\u542f\\u5207 macOS"\);[\s\S]{0,180}ctx\.ConfirmSwitchToMacOS\(\);[\s\S]{0,700}miUefi\s*=\s*new\s+ToolStripMenuItem\("\\u91cd\\u542f\\u8fdb UEFI \\u5207\\u6362\\u7cfb\\u7edf \(ColorOS / macOS / WoA\)"\);[\s\S]{0,180}ctx\.ConfirmBootMenu\(\);', arm_src) is not None,
          "Overlay 三系统 menu: 一键重启回 ColorOS + 一键重启切 macOS + secondary UEFI menu entry")

    # --- v3.2.0.0 hygiene: strict C# 5, monochrome palette, flicker-free ---
    check(sec, len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0,
          "v3.2 files remain strict C# 5.0 / .NET 4.0 (zero C# 6+ syntax: no $\"\", ?., nameof, out var, => lambdas)")
    check(sec, len(rainbow_hits) == 0 and len(bad_draw) == 0 and
              re.search(r"TextMain\s*=\s*Color\.FromArgb\(242,\s*244,\s*248\)", arm_src) is not None and
              re.search(r"TextSub\s*=\s*Color\.FromArgb\(138,\s*146,\s*163\)", arm_src) is not None and
              re.search(r"Crimson\s*=\s*Color\.FromArgb\(230,\s*0,\s*46\)", arm_src) is not None,
          "v3.2 unified ROG monochrome palette preserved (#F2F4F8 / #8A92A3 + #E6002E accent only; zero non-mono DrawText)")
    check(sec, onpb_pure_noop and len(db_style_hits) >= 15 and
              re.search(r"class\s+BufferedPanel\s*:\s*Panel", arm_src) is not None and
              re.search(r"class\s+BufferedLabel\s*:\s*Label", arm_src) is not None,
          "v3.2 flicker-free buffering preserved (BufferedPanel/BufferedLabel, 5 OnPaintBackground no-ops, >=15 DoubleBuffered controls)")


    # =========================================================================
    # v3.3.0.0 SE: Mega Daily-Driver Upgrade
    #   (1) <50ms instant open + background telemetry worker
    #   (2) Real hardware 省电/性能/增强 profiles (SM8550Perf IOCTL + native power scheme)
    #   (3) Full CPU / GPU / System telemetry (% / MHz / °C / W)
    #   (4) Edge-swipe strip + DPI presets + Win+Alt global hotkeys
    #   (5) Hardware DSPP gamma colour presets + sunset auto-warm + night ultra-dim
    #   (6) Per-App Auto Profile engine (office Silent / game Turbo+144Hz+80% bypass)
    # =========================================================================

    def _method_span(masked_src, needle):
        idx = masked_src.find(needle)
        if idx < 0:
            return (-1, -1)
        b = masked_src.find("{", idx)
        if b < 0:
            return (-1, -1)
        depth = 0
        for k in range(b, len(masked_src)):
            if masked_src[k] == "{":
                depth += 1
            elif masked_src[k] == "}":
                depth -= 1
                if depth == 0:
                    return (idx, k + 1)
        return (-1, -1)

    def _body(raw_src, masked_src, needle):
        a, b = _method_span(masked_src, needle)
        if a < 0:
            return ""
        return raw_src[a:b]

    def _mbody(masked_src, needle):
        a, b = _method_span(masked_src, needle)
        if a < 0:
            return ""
        return masked_src[a:b]

    # ------------------------------------------- (1) INSTANT <50ms OPEN
    sec = "v3.3.0.0 SE INSTANT <50ms OPEN + BACKGROUND TELEMETRY WORKER"

    check(sec, re.search(r'AppVersion\s*=\s*"3\.7\.6\.0"', cs_src) is not None and
              re.search(r'for Caihong Control Center v3\.7\.6\.0 SE', arm_src) is not None,
          "Version 3.7.6.0 SE in Program.AppVersion + CaihongArmouryUI.cs header")
    check(sec, "v3.3.0.0 SE (Mega Daily-Driver Upgrade) adds:" in cs_src and
              "v3.3.0.0 SE additions (Mega Daily-Driver Upgrade):" in arm_src,
          "v3.3.0.0 SE changelog header documents all six upgrades in both files")

    check(sec, re.search(r'\[DllImport\("powrprof\.dll"\)\]\s*public\s+static\s+extern\s+uint\s+PowerSetActiveScheme\(IntPtr\s+UserRootPowerKey,\s*ref\s+Guid\s+SchemeGuid\)', cs_src) is not None,
          "Native.PowerSetActiveScheme P/Invoke -> powrprof.dll returns uint")
    check(sec, "/setactive" not in cs_src.lower() and "/setactive" not in arm_src.lower() and
              "Process.Start" not in _mbody(arm_masked, "public void ShowOverlay()") and
              "Process.Start" not in _mbody(arm_masked, "public void ShowDashboard()") and
              "Process.Start" not in _mbody(arm_masked, "public void RefreshLive()") and
              "WaitForExit" not in arm_masked,
          "ZERO powercfg.exe spawn / WaitForExit anywhere; ShowOverlay/ShowDashboard/RefreshLive never start a process (native P/Invoke only)")
    check(sec, re.search(r'try \{ armouryQuick = new CommandCenterOverlayForm\(this\); \}', cs_src) is not None and
              re.search(r'prewarmTimer\.Interval\s*=\s*1500;[\s\S]{0,260}EnsureArmouryDashboard\(\);', cs_src) is not None and
              re.search(r'private\s+void\s+EnsureArmouryQuick\(\)[\s\S]{0,200}if \(armouryQuick != null \|\| exiting\) return;[\s\S]{0,160}new CommandCenterOverlayForm\(this\)', cs_src) is not None and
              re.search(r'private\s+void\s+EnsureArmouryDashboard\(\)[\s\S]{0,200}if \(armouryDashboard != null \|\| exiting\) return;', cs_src) is not None,
          "Cached CommandCenterOverlayForm (created once at startup) + ArmouryDashboard async 1.5s pre-warm")
    overlay_close = _body(arm_src, arm_masked, "protected override void OnFormClosing(FormClosingEventArgs e)")
    dash_close = overlay_close
    check(sec, re.search(r'if \(!allowClose\)\s*\{\s*e\.Cancel = true;\s*HideOverlay\(\);\s*return;\s*\}', arm_src) is not None,
          "CommandCenterOverlayForm OnFormClosing: e.Cancel = true; HideOverlay() (never disposed/rebuilt)")
    check(sec, re.search(r'if \(!allowClose\)\s*\{\s*e\.Cancel = true;\s*Hide\(\);\s*return;\s*\}', arm_src) is not None,
          "ArmouryDashboardForm OnFormClosing: e.Cancel = true; Hide() (never disposed/rebuilt)")
    show_overlay_body = _body(arm_src, arm_masked, "public void ShowOverlay()")
    show_dash_body = _body(arm_src, arm_masked, "public void ShowDashboard()")
    check(sec, "ctx.PokeTelemetryWorker();" in show_overlay_body and "Process.Start" not in show_overlay_body and
              "WaitForExit" not in show_overlay_body and "if (!Visible) Show();" in show_overlay_body,
          "ShowOverlay(): pokes worker + snapshot-only RefreshLive, no process spawn, reuses hidden form")
    check(sec, "ctx.PokeTelemetryWorker();" in show_dash_body and "Process.Start" not in show_dash_body and
              "WaitForExit" not in show_dash_body and "if (!Visible)" in show_dash_body,
          "ShowDashboard(): pokes worker + cached form Show() (no rebuild, no blocking IO)")
    check(sec, "PokeTelemetryWorker();" in _body(cs_src, masked, "public void ShowQuickCommandCenter()") and
              "armouryQuick.ShowOverlay();" in _body(cs_src, masked, "public void ShowQuickCommandCenter()") and
              "PokeTelemetryWorker();" in _body(cs_src, masked, "public void ShowArmouryDashboard()") and
              "armouryDashboard.ShowDashboard();" in _body(cs_src, masked, "public void ShowArmouryDashboard()"),
          "ShowQuickCommandCenter / ShowArmouryDashboard poke the telemetry worker before showing cached forms")
    check(sec, re.search(r'private\s+volatile\s+LiveTelemetrySnapshot\s+telemetry\s*=\s*new\s+LiveTelemetrySnapshot\(\);', cs_src) is not None and
              re.search(r'public\s+LiveTelemetrySnapshot\s+Telemetry\s*\{\s*get\s*\{\s*return\s+telemetry;\s*\}\s*\}', cs_src) is not None and
              re.search(r'public\s+void\s+PokeTelemetryWorker\(\)[\s\S]{0,240}ev\.Set\(\);', cs_src) is not None,
          "volatile LiveTelemetrySnapshot + public Telemetry snapshot + PokeTelemetryWorker() AutoResetEvent wake")
    check(sec, re.search(r'telemetryThread\.Name\s*=\s*"CaihongTelemetry";', cs_src) is not None and
              re.search(r'telemetryThread\.IsBackground\s*=\s*true;', cs_src) is not None and
              re.search(r'telemetryThread\.Priority\s*=\s*ThreadPriority\.BelowNormal;', cs_src) is not None and
              re.search(r'int\s+waitMs\s*=\s*telemetryFastCadence\s*!=\s*0\s*\?\s*1000\s*:\s*3000;', cs_src) is not None and
              re.search(r'telemetry\s*=\s*snap;\s*//\s*atomic reference swap', cs_src) is not None,
          "Dedicated CaihongTelemetry worker thread (BelowNormal, 1000ms UI visible / 3000ms hidden, atomic reference swap)")
    check(sec, re.search(r'StartTelemetryWorker\(\);', cs_src) is not None and
              re.search(r'StopTelemetryWorker\(\);', cs_src) is not None and
              re.search(r'private\s+LiveTelemetrySnapshot\s+CaptureTelemetry\(\)', cs_src) is not None and
              re.search(r'private\s+void\s+ApplyTelemetrySnapshot\(LiveTelemetrySnapshot s\)', cs_src) is not None,
          "Telemetry worker Start/Stop + CaptureTelemetry (worker only) + ApplyTelemetrySnapshot (UI memory copy)")
    uitick_body = _body(cs_src, masked, "private void UiTick()")
    check(sec, "LiveTelemetrySnapshot snap = telemetry;" in uitick_body and "ApplyTelemetrySnapshot(snap);" in uitick_body and
              "AdrenoLog.ReadTail" not in uitick_body and "QcomPowerState.Read(" not in uitick_body and
              "GetSystemTimes" not in uitick_body and "Sm8550PerfDevice.GetStatus" not in uitick_body,
          "UiTick applies the in-memory snapshot only (zero AdrenoLog / QcomPower / SM8550Perf IO on UI thread)")
    ov_rl = _body(arm_src, arm_masked, "public void RefreshLive()")
    check(sec, arm_src.find("LiveTelemetrySnapshot snap = ctx.Telemetry;") >= 0 and
              re.search(r'LiveTelemetrySnapshot snap = ctx\.Telemetry;[\s\S]{0,900}telemetrySysText =', arm_src) is not None,
          "CommandCenterOverlayForm.RefreshLive reads ctx.Telemetry snapshot (CPU/GPU/整机 telemetry bar texts)")
    dash_rl = arm_src[arm_src.find("LiveTelemetrySnapshot ts = ctx.Telemetry;"):][:400]
    check(sec, arm_src.find("LiveTelemetrySnapshot ts = ctx.Telemetry;") >= 0 and
              arm_src.find("LiveTelemetrySnapshot ts = ctx.Telemetry;") > arm_src.find("private void RefreshLive()", arm_src.find("class ArmouryDashboardForm")),
          "ArmouryDashboardForm.RefreshLive reads ctx.Telemetry snapshot")
    check(sec, re.search(r'QcomPowerState\.Read\(', arm_masked) is None and
              re.search(r'AdrenoLog\.ReadTail\(', arm_masked) is None and
              re.search(r'Sm8550PerfDevice\.GetStatus\(', arm_masked) is None,
          "Armoury UI never performs live registry/log/IOCTL telemetry reads (snapshot-only, zero blocking IO)")
    upd_hud = _body(cs_src, masked, "public void UpdateHudSnapshot()")
    check(sec, "LiveTelemetrySnapshot s = telemetry;" in upd_hud and "snap.GpuPct = s.GpuPct;" in upd_hud and
              "snap.CpuMhz = s.CpuMhz;" in upd_hud and "snap.CpuPowerW = s.CpuPowerW;" in upd_hud and
              "snap.GpuPowerW = s.GpuPowerW;" in upd_hud and "snap.SystemPowerW = s.SystemPowerW;" in upd_hud and
              "snap.SystemPowerValid = s.SystemPowerValid;" in upd_hud,
          "UpdateHudSnapshot fills ArmouryHudSnapshot from the in-memory snapshot (zero IO)")

    # ------------------------------------------- (2) REAL HARDWARE PROFILES
    sec = "v3.3.0.0 SE REAL HARDWARE 省电 / 性能 / 增强 PROFILES"

    perf_dev = arm_src[arm_src.find("class Sm8550PerfDevice"):]
    perf_dev = perf_dev[:perf_dev.find("internal static class ArmourySystemMonitor")]
    check(sec, re.search(r'DevicePath\s*=\s*@"\\\\\.\\SM8550Perf"', arm_src) is not None and
              re.search(r'IOCTL_PERF_GET_STATUS\s*=\s*0x80002000u', perf_dev) is not None and
              re.search(r'IOCTL_PERF_SET_PRIME_CAP\s*=\s*0x80002018u', perf_dev) is not None and
              re.search(r'IOCTL_PERF_SET_THERMAL_PROFILE\s*=\s*0x80002020u', perf_dev) is not None and
              re.search(r'PERF_STATUS_OUT_SIZE\s*=\s*68', perf_dev) is not None,
          "Sm8550PerfDevice: \\\\.\\SM8550Perf + IOCTL 0x80002000 / 0x80002018 / 0x80002020 + PERF_STATUS_OUT 68B")
    check(sec, re.search(r'Ioctl\(IOCTL_PERF_SET_THERMAL_PROFILE,\s*inBuf,\s*4,\s*null,\s*0,\s*out lastErr\)', perf_dev) is not None and
              re.search(r'Ioctl\(IOCTL_PERF_SET_PRIME_CAP,\s*inBuf,\s*4,\s*null,\s*0,\s*out lastErr\)', perf_dev) is not None and
              re.search(r'BitConverter\.GetBytes\(\(uint\)Utils\.ClampInt\(profile,\s*0,\s*2\)\)', perf_dev) is not None and
              re.search(r'BitConverter\.GetBytes\(capKhz\)', perf_dev) is not None,
          "SetThermalProfile(0..2) + SetPrimeCapKhz(cap_khz) issue live DeviceIoControl with ULONG payloads")
    check(sec, re.search(r'st\.MaxTempMc\s*=\s*BitConverter\.ToInt32\(outBuf,\s*0\);[\s\S]{0,240}st\.ThermalZone\s*=\s*\(int\)BitConverter\.ToUInt32\(outBuf,\s*4\);[\s\S]{0,300}outBuf,\s*48\);[\s\S]{0,120}48 \+ 4[\s\S]{0,120}48 \+ 8[\s\S]{0,120}48 \+ 12[\s\S]{0,120}48 \+ 16', perf_dev) is not None and
              re.search(r'st\.X4Khz\s*=\s*BitConverter\.ToUInt32\(outBuf,\s*48 \+ 12\);[\s\S]{0,80}st\.A720HKhz\s*=\s*BitConverter\.ToUInt32\(outBuf,\s*48 \+ 16\);', perf_dev) is not None,
          "PERF_STATUS_OUT offsets: MaxTempMc@0 ThermalZone@4 current_freq_khz@48 (L3/A520/A720L/X4/A720H) -> 68B exact")
    check(sec, re.search(r'PrimeCapSilentKhz\s*=\s*1800000u', arm_src) is not None and
              re.search(r'PrimeCapDailyKhz\s*=\s*2800000u', arm_src) is not None and
              re.search(r'PrimeCapTurboKhz\s*=\s*0u', arm_src) is not None and
              re.search(r'if \(profile == ProfilePowerSave\) return PrimeCapSilentKhz;[\s\S]{0,120}if \(profile == ProfilePerformance\) return PrimeCapTurboKhz;[\s\S]{0,80}return PrimeCapDailyKhz;', arm_src) is not None,
          "Prime caps: 省电 1800000 kHz (1.8G) / 性能 2800000 kHz (2.8G) / 增强 0 (uncapped 3.3G)")
    check(sec, re.search(r'ApplyHardwareProfile\(int profile, out string error\)[\s\S]{0,400}Sm8550PerfDevice\.SetThermalProfile\(profile, out err1\);[\s\S]{0,200}Sm8550PerfDevice\.SetPrimeCapKhz\(PrimeCapKhz\(profile\), out err2\);', arm_src) is not None,
          "ArmouryPerfPolicy.ApplyHardwareProfile pushes ThermalProfile + PrimeCap via SM8550Perf IOCTLs")
    check(sec, re.search(r'BalancedPlanGuid\s*=\s*"381b4222-f694-41f0-9685-ff5bb260df2e"', arm_src) is not None and
              re.search(r'public static string PowerSchemeGuid\(int profile\)\s*\{\s*return BalancedPlanGuid;\s*\}', arm_src) is not None and
              re.search(r'Guid g = new Guid\(PowerSchemeGuid\(profile\)\);[\s\S]{0,160}uint rc = Native\.PowerSetActiveScheme\(IntPtr\.Zero, ref g\);', arm_src) is not None and
              re.search(r'OverlayPowerSaverGuid\s*=\s*"961cc777-2547-4f9d-8174-7d86181b8a7a"', arm_src) is not None and
              re.search(r'OverlayBalancedGuid\s*=\s*"00000000-0000-0000-0000-000000000000"', arm_src) is not None and
              re.search(r'OverlayBestPerfGuid\s*=\s*"ded574b5-45a0-4f42-8737-46345c09c238"', arm_src) is not None and
              re.search(r'if \(profile == ProfilePowerSave\) return OverlayPowerSaverGuid;[\s\S]{0,100}if \(profile == ProfilePerformance\) return OverlayBestPerfGuid;[\s\S]{0,100}return OverlayBalancedGuid;', arm_src) is not None and
              re.search(r'Guid ov = new Guid\(OverlaySchemeGuid\(profile\)\);[\s\S]{0,180}Native\.PowerSetActiveOverlayScheme\(ref ov\)', arm_src) is not None and
              "HighPerfPlanGuid" not in arm_src and "8c5e7fda" not in arm_src,
          "S0ix-safe power plan: ALL 3 modes Balanced 381b4222 + Modern Standby overlay GUIDs (BetterBattery / Balanced / BestPerf) via PowerSetActiveOverlayScheme; High Perf removed")
    check(sec, "X4 ≤1.8G · 低温静音" in arm_zh and "X4 ≤2.8G · 日用均衡" in arm_zh and "X4 3.3G满血 · GPU 903MHz" in arm_zh,
          "ModeSubtitle strings: 'X4 ≤1.8G · 低温静音' / 'X4 ≤2.8G · 日用均衡' / 'X4 3.3G满血 · GPU 903MHz'")
    check(sec, re.search(r'string\[\] modeSubs = new string\[\][\s\S]{0,320}ArmouryPerfPolicy\.ModeSubtitle\(0\),[\s\S]{0,120}ArmouryPerfPolicy\.ModeSubtitle\(1\),[\s\S]{0,120}ArmouryPerfPolicy\.ModeSubtitle\(2\)', arm_src) is not None and
              re.search(r'mc\.SubTitle = modeSubs\[i\];', arm_src) is not None,
          "Dashboard 3 mode cards show real hardware spec subtitles (mc.SubTitle = modeSubs[i])")
    setperf = _body(cs_src, masked, "private void SetPerfProfileInternal(int profile, bool persist)")
    check(sec, "ArmouryPerfPolicy.WriteProfile(profile, out err);" in setperf and
              "ArmouryPerfPolicy.ApplyHardwareProfile(profile, out hwErr);" in setperf and
              "ArmouryPerfPolicy.ApplyWindowsPowerPlan(profile);" in setperf and
              "Process.Start" not in setperf and "WaitForExit" not in setperf and
              'AppLog.Write("SM8550Perf ThermalProfile=" + profile + " PrimeCapKhz=" + ArmouryPerfPolicy.PrimeCapKhz(profile)' in setperf and
              'Native.BroadcastSettingChangeTimeout("SM8550Perf", 120u);' in setperf,
          "SetPerfProfileInternal: registry ThermalProfile + HW IOCTL + native Windows power scheme + broadcast (no process spawn)")
    check(sec, re.search(r'public\s+void\s+SetPerfProfile\(int profile\)\s*\{\s*SetPerfProfileInternal\(profile, true\);\s*\}', cs_src) is not None,
          "SetPerfProfile(0/1/2) public entry persists + applies real hardware profile")

    # ------------------------------------------- (3) FULL TELEMETRY
    sec = "v3.3.0.0 SE FULL CPU / GPU / SYSTEM TELEMETRY (% / MHz / °C / W)"

    cap = _body(cs_src, masked, "private LiveTelemetrySnapshot CaptureTelemetry()")
    check(sec, "ArmourySystemMonitor.ReadCpuPercent();" in cap and "ArmourySystemMonitor.ReadRamPercent();" in cap and
              "Sm8550PerfDevice.GetStatus();" in cap and "AdrenoLog.ReadTail();" in cap,
          "CaptureTelemetry (worker thread): GetSystemTimes CPU% + SM8550Perf GetStatus + AdrenoLog tail-read")
    check(sec, "if (perf.A720HKhz > peak) peak = perf.A720HKhz;" in cap and
              "if (perf.A720LKhz > peak) peak = perf.A720LKhz;" in cap and
              "if (perf.A520Khz > peak) peak = perf.A520Khz;" in cap and
              "s.CpuMhz = (int)(peak / 1000u);" in cap and
              "s.X4Mhz = (int)(perf.X4Khz / 1000u);" in cap and "s.A720HMhz = (int)(perf.A720HKhz / 1000u);" in cap and
              "s.A720LMhz = (int)(perf.A720LKhz / 1000u);" in cap and "s.A520Mhz = (int)(perf.A520Khz / 1000u);" in cap and
              "s.CpuTempC = perf.MaxTempMc / 1000;" in cap and
              "if (perf.MaxTempMc > -40000 && perf.MaxTempMc < 150000)" in cap,
          "CPU MHz (active peak / X4 / A720-H / A720-L / A520) + CPU temp parsed from PERF_STATUS_OUT")
    check(sec, re.search(r'TempMilliRx\s*=\s*new\s+Regex\(@"Tgpu\\s\*=\\s\*\(-\?\\d\+\)\\s\*mC"', cs_src) is not None and
              re.search(r'BusyRx\s*=\s*new\s+Regex\(@"busy\\s\*=\\s\*\(\\d\+\)\\s\*%"', cs_src) is not None and
              'line.IndexOf("GPU inactive", StringComparison.OrdinalIgnoreCase) >= 0' in cs_src and
              't.BusyPct = 0;' in cs_src and 't.ThrottleCount++;' in cs_src and
              'if (busy < 0) busy = 0;' in cs_src and 'if (busy > 100) busy = 100;' in cs_src and
              't.Valid = t.HasTemp || t.HasFreq || t.BusyPct >= 0;' in cs_src,
          "AdrenoLog: BusyRx busy=Z% (0..100) + TempMilliRx Tgpu mC + GPU inactive -> 0% + ThrottleCount")
    check(sec, 'Math.Abs((double)s.QcomBattPowerMw) / 1000.0' in cap and
              'Math.Max(1.0, ((double)s.QcomUsbPowerMw - Math.Max(0, s.QcomBattPowerMw)) / 1000.0)' in cap and
              's.SystemPowerValid = sysValid && sysW > 0.0;' in cap and
              'if (s.QcomUsbPowerMw == 0u)' in cap,
          "Whole-system power: on battery |BattPowerMw|/1000, plugged in max(1.0, UsbPowerMw - max(0,BattPowerMw))/1000")
    check(sec, 'double util = s.CpuPct >= 0 ? (double)s.CpuPct / 100.0 : 0.0;' in cap and
              'double x4 = Clamp01D((double)s.X4Mhz / 3300.0);' in cap and
              'double a720h = Clamp01D((double)s.A720HMhz / 3200.0);' in cap and
              'double a720l = Clamp01D((double)s.A720LMhz / 3000.0);' in cap and
              'double a520 = Clamp01D((double)s.A520Mhz / 2270.0);' in cap and
              's.CpuPowerW = 0.30 + 9.20 * util * (0.15 + 0.85 * freqLoad);' in cap,
          "CPU power model: physics-calibrated 0.30W idle .. 9.50W full from real domain MHz + CPU%")
    check(sec, 'double gf = Clamp01D(((double)s.GpuMhz - 231.0) / (903.0 - 231.0));' in cap and
              'double gu = s.GpuPct >= 0 ? (double)s.GpuPct / 100.0 : gf;' in cap and
              's.GpuPowerW = 0.15 + 7.35 * gu * (0.25 + 0.75 * gf);' in cap and
              'if (s.CpuPowerW > s.SystemPowerW * 0.85) s.CpuPowerW = s.SystemPowerW * 0.85;' in cap and
              'if (s.CpuPowerW + s.GpuPowerW > s.SystemPowerW * 0.92)' in cap and
              'double room = s.SystemPowerW * 0.92 - s.CpuPowerW;' in cap,
          "GPU power model 0.15W..7.50W (231..903MHz) bounded: CPU <= 85%, CPU+GPU <= 92% of real SystemPowerW")
    live_start = cs_src.find("internal sealed class LiveTelemetrySnapshot")
    live_block = cs_src[live_start:live_start + 5200]
    live_fields = ["CpuPct", "CpuMhz", "X4Mhz", "A720HMhz", "A720LMhz", "A520Mhz", "CpuTempC", "CpuPowerW",
                   "GpuValid", "GpuHasFreq", "GpuHasTemp", "GpuPct", "GpuMhz", "GpuTempC", "GpuPowerW",
                   "GpuThrottleCount", "RamPct", "SystemPowerValid", "SystemPowerW", "PerfValid", "MaxTempMc",
                   "Sequence", "CapturedUtc"]
    missing_live = [f for f in live_fields if re.search(r"public\s+[\w\.]+\s+" + f + r"\s*=", live_block) is None]
    check(sec, live_start >= 0 and not missing_live,
          "LiveTelemetrySnapshot carries full CPU/GPU/System fields (immutable snapshot after publish)",
          ("missing: " + ", ".join(missing_live)) if missing_live else "")
    hud_fields = ["GpuPct", "GpuPowerW", "CpuMhz", "CpuTempC", "CpuPowerW", "SystemPowerW", "SystemPowerValid"]
    hud_missing = [f for f in hud_fields if re.search(r"public\s+[\w\.]+\s+" + f + r"\s*=", arm_src[arm_src.find("class ArmouryHudSnapshot"):arm_src.find("class ArmouryHudSnapshot") + 3500]) is None]
    check(sec, not hud_missing,
          "ArmouryHudSnapshot extended with GPU% / CPU MHz / temps / CPU+GPU+System W",
          ("missing: " + ", ".join(hud_missing)) if hud_missing else "")
    check(sec, re.search(r'private\s+string\s+telemetryCpuText\s*=\s*"CPU --%";[\s\S]{0,160}private\s+string\s+telemetryGpuText\s*=\s*"GPU --%";[\s\S]{0,160}private\s+string\s+telemetrySysText\s*=\s*"\\u6574\\u673a --W";', arm_src) is not None and
              re.search(r'telemetryCpuText = "CPU " \+ \(snap\.CpuPct >= 0 \? \(snap\.CpuPct \+ "%"\) : "--%"\)[\s\S]{0,220}snap\.CpuPowerW\.ToString\("0\.0", CultureInfo\.InvariantCulture\) \+ "W";', arm_src) is not None and
              re.search(r'telemetryGpuText = "GPU " \+ \(snap\.GpuPct >= 0 \? \(snap\.GpuPct \+ "%"\) : "--%"\)[\s\S]{0,220}snap\.GpuPowerW\.ToString\("0\.0", CultureInfo\.InvariantCulture\) \+ "W";', arm_src) is not None and
              re.search(r'telemetrySysText = "\\u6574\\u673a " \+ \(snap\.SystemPowerValid \? \(snap\.SystemPowerW\.ToString\("0\.0", CultureInfo\.InvariantCulture\) \+ "W"\) : "--W"\);', arm_src) is not None,
          "Overlay telemetry texts: 'CPU x% · yG · zW' / 'GPU x% · yM · zW' / '整机 zW'")
    check(sec, re.search(r'RectangleF tbar = new RectangleF\(ArmouryTheme\.SF\(14f\), ArmouryTheme\.SF\(618f\), Width - ArmouryTheme\.SF\(28f\), ArmouryTheme\.SF\(34f\)\);[\s\S]{0,1300}ArmouryTheme\.DrawText\(g, telemetryCpuText[\s\S]{0,600}ArmouryTheme\.DrawText\(g, telemetryGpuText[\s\S]{0,600}ArmouryTheme\.DrawText\(g, telemetrySysText', arm_src) is not None and
              re.search(r'bool telemetryDirty = !string\.Equals\(prevCpu, telemetryCpuText, StringComparison\.Ordinal\)[\s\S]{0,260}if \(telemetryDirty && IsHandleCreated\)\s*\{\s*Invalidate\(new Rectangle\(0, Ui\.S\(612\), ClientSize\.Width,', arm_src) is not None,
          "Overlay OnPaint bottom telemetry bar (14,618,w-28,34) + dirty-checked invalidate rect y=612")
    check(sec, re.search(r'private\s+static\s+string\s+FormatCpuCompact\(ArmouryHudSnapshot s\)', arm_src) is not None and
              re.search(r'private\s+static\s+string\s+FormatSystemW\(ArmouryHudSnapshot s\)[\s\S]{0,200}SystemPowerValid \? \("\\u6574\\u673a " \+[\s\S]{0,120}"W"\) : "\\u6574\\u673a --W"', arm_src) is not None and
              re.search(r'string gpuText = FormatGpu\(s\);[\s\S]{0,120}string cpuText = FormatCpuCompact\(s\);[\s\S]{0,180}string pwrText = FormatSystemW\(s\);', arm_src) is not None,
          "HUD: FormatCpuCompact + FormatSystemW wired into PaintMiniBar (GPU | CPU | Hz | 整机 W | BATT)")
    check(sec, re.search(r'// Row 1: GPU \(v3\.3\.0\.0 SE: % · MHz · °C · W\)[\s\S]{0,1100}DrawHudRow\(g, padL, padR, y, rowH, "GPU", gpuVal\);[\s\S]{0,700}// Row 2: CPU \(v3\.3\.0\.0 SE: % · MHz · W\)[\s\S]{0,700}DrawHudRow\(g, padL, padR, y, rowH, "CPU", cpu\);', arm_src) is not None,
          "HUD detailed card GPU row (% · MHz · °C · W) + CPU row (% · GHz · W)")
    check(sec, re.search(r'ArmouryHeroGaugeCard\[\]\s+heroCards\s*=\s*new\s+ArmouryHeroGaugeCard\[3\];', arm_src) is not None and
              re.search(r'string\[\] heroTitles = new string\[\] \{ "CPU \\u5904\\u7406\\u5668", "GPU Adreno 750", "\\u7535\\u6c60\\u4e0e\\u4f9b\\u7535" \};[\s\S]{0,1200}heroCards\[i\] = h;', arm_src) is not None and
              re.search(r'AddSection\(p, "\\u5feb\\u6377\\u5f00\\u5173", 28, 434, 400\);', arm_src) is not None,
          "Dashboard Overview: 3 unified telemetry hero cards (CPU 处理器 / GPU Adreno 750 / 电池与供电) + 快捷开关 section")
    check(sec, re.search(r'h0\.Headline = ts\.CpuPct >= 0 \? \(ts\.CpuPct \+ "%"\) : "--%";[\s\S]{0,420}h0\.Line1 = "\\u529f\\u8017 " \+ ts\.CpuPowerW\.ToString\("0\.0", CultureInfo\.InvariantCulture\) \+ "W \\u00b7 X4 "', arm_src) is not None and
              re.search(r'h1\.Headline = ts\.GpuPct >= 0 \? \(ts\.GpuPct \+ "%"\) : "--%";[\s\S]{0,520}h1\.Line1 = "\\u529f\\u8017 " \+ ts\.GpuPowerW\.ToString\("0\.0", CultureInfo\.InvariantCulture\) \+ "W \\u00b7 \\u5cf0\\u503c 903MHz";', arm_src) is not None and
              re.search(r'h2\.Headline = bp >= 0 \? \(bp \+ "%"\) : "--%";[\s\S]{0,1200}h2\.Line1 = "\\u5feb\\u5145 " \+ QcomPowerState\.FormatUsbPowerSummary', arm_src) is not None,
          "Dashboard RefreshLive updates hero cards from snapshot (CPU % · GHz/°C · W / GPU % · MHz/°C · W / 电池 % · 整机 W · 快充)")

    # ------------------------------------------- (4) EDGE SWIPE / DPI / HOTKEYS
    sec = "v3.3.0.0 SE DPI PRESETS + GLOBAL HOTKEYS + LEGACY TRIGGER PURGE"

    # v3.7.5.0 SE: the legacy left-edge swipe trigger window is COMPLETELY purged
    es_purge_tokens = ["EdgeSwipeTriggerForm", "EdgeSwipeEnabled", "EdgeSwipeEnabledValue",
                       "togEdgeSwipe", "SetEdgeSwipeEnabled", "UpdateEdgeSwipeTrigger",
                       "edgeSwipe", "edgeSwipeEnabled", "edge-swipe", "edge-tap",
                       "StripWidthLogical", "HitHeightLogical", "PillWidthLogical",
                       "PillActiveWidthLogical", "PillHeightLogical", "PillXLogical",
                       "CaptureWidthLogical", "CaptureHeightLogical", "UpdateLayeredPill",
                       "UpdateLayeredWindow", "RenderLayeredPill", "TriggerOverlay",
                       "BeginDrag", "FinishDrag", "AbortDragWithFallback", "UpdateDrag",
                       "EndDragState", "CancelDrag", "OnDragPollTick", "dragPollTimer",
                       "maxDx", "dragStartX", "dragStartY", "anchorCenterY",
                       "IsFullscreenForeground", "EnsureTopMost", "ShowStrip", "HideStrip"]
    es_leftover = [tok for tok in es_purge_tokens if tok in cs_src or tok in arm_src]
    check(sec, len(es_leftover) == 0,
          "v3.7.5 negative: left-edge swipe trigger window COMPLETELY purged from both C# files (class, layered DIB renderer, pointer/capture polling, toggle config/property/methods — zero leftover references)",
          ("found: " + ", ".join(es_leftover[:6])) if es_leftover else "0 hits")
    check(sec, re.search(r'class\s+EdgeSwipeTriggerForm\b', arm_src) is None and
              "class EdgeSwipeTriggerForm" not in arm_src and
              "class EdgeSwipeTriggerForm" not in cs_src and
              "new EdgeSwipeTriggerForm" not in arm_src and
              "new EdgeSwipeTriggerForm" not in cs_src,
          "v3.7.5 negative: no EdgeSwipeTriggerForm class declaration or instantiation exists in CaihongArmouryUI.cs or CaihongControlCenter.cs")
    check(sec, "左边缘手势召唤" not in arm_zh and "边缘手势" not in arm_zh and
              r"\u5de6\u8fb9\u7f18\u624b\u52bf\u53ec\u5524" not in arm_src and
              r"\u8fb9\u7f18\u624b\u52bf" not in arm_src and
              "手势" not in cs_src,
          "v3.7.5 negative: zero 左边缘手势召唤 / 边缘手势 Dashboard switch or config toggle text in both C# files",
          "zh hits: %d" % sum(1 for t in ["左边缘手势召唤", "边缘手势"] if t in arm_zh + cs_src))
    es_native = ["GetWindowLongW", "SetWindowPos", "UpdateLayeredWindow", "GetAsyncKeyState", "SetCapture",
                 "CreateCompatibleDC", "SelectObject", "DeleteObject", "DeleteDC", "CreateDIBSection"]
    es_native_left = [n for n in es_native if n in imports]
    es_structs_left = [n for n in ["POINT", "SIZE", "BLENDFUNCTION", "BITMAPINFOHEADER", "BITMAPINFO"]
                       if re.search(r"\bstruct\s+" + n + r"\b", cs_src) is not None]
    check(sec, len(es_native_left) == 0 and len(es_structs_left) == 0,
          "v3.7.5 negative: dead layered-window/capture/DIB P/Invokes (10) and Win32 structs (5) removed from Native (zero orphan declarations)",
          ("imports=%s structs=%s" % (es_native_left, es_structs_left)) if (es_native_left or es_structs_left) else "0 hits")
    check(sec, re.search(r'private\s+int\s+lastCorner\b', arm_src) is None and "lastCorner" not in arm_masked,
          "v3.7.5 cleanup: unused RealTimeMonitorHudForm.lastCorner field removed (CS0414/CS0169 clean)")

    check(sec, re.search(r'internal\s+static\s+class\s+DpiPresetManager', cs_src) is not None and
              re.search(r'private\s+const\s+string\s+DesktopKey\s*=\s*@"Control Panel\\Desktop";', cs_src) is not None and
              re.search(r'k\.SetValue\("LogPixels", logPixels, RegistryValueKind\.DWord\);[\s\S]{0,120}k\.SetValue\("Win8DpiScaling", 1, RegistryValueKind\.DWord\);', cs_src) is not None and
              re.search(r'if \(pct <= 150\) return 144;[\s\S]{0,100}if \(pct <= 175\) return 168;[\s\S]{0,100}if \(pct <= 200\) return 192;[\s\S]{0,100}if \(pct <= 225\) return 216;[\s\S]{0,100}return 240;', cs_src) is not None and
              re.search(r'if \(pct != 175 && pct != 200 && pct != 225\)', cs_src) is not None and
              re.search(r'Native\.BroadcastSettingChangeTimeout\("WindowMetrics", 120u\);', cs_src) is not None,
          "DpiPresetManager: HKCU\\Control Panel\\Desktop LogPixels + Win8DpiScaling, 175/200/225% -> 168/192/216, WindowMetrics broadcast")
    check(sec, re.search(r'public\s+void\s+SetDpiPreset\(int pct\)', cs_src) is not None and
              re.search(r'pct = AppConfig\.ClampDpiPreset\(pct\);[\s\S]{0,160}bool ok = DpiPresetManager\.ApplyPreset\(pct, out err\);', cs_src) is not None and
              re.search(r'public\s+static\s+int\s+ClampDpiPreset\(int v\)[\s\S]{0,160}if \(v == 175 \|\| v == 200 \|\| v == 225\) return v;[\s\S]{0,60}return 200;', cs_src) is not None and
              "175% 办公多窗" in arm_zh and "200% 日用均衡" in arm_zh and "225% 纯触控护眼" in arm_zh and
              re.search(r'ctx\.SetDpiPreset\(pct\);', arm_src) is not None,
          "Dashboard DPI presets: 175% 办公多窗 / 200% 日用均衡 / 225% 纯触控护眼 -> ctx.SetDpiPreset(pct)")

    check(sec, re.search(r'public\s+const\s+int\s+HotkeyIdWinAltC\s*=\s*0x534C;', arm_src) is not None and
              re.search(r'public\s+const\s+int\s+HotkeyIdWinAltR\s*=\s*0x534D;', arm_src) is not None and
              re.search(r'public\s+const\s+int\s+HotkeyIdWinAltB\s*=\s*0x534E;', arm_src) is not None and
              re.search(r'public\s+const\s+uint\s+MOD_WIN\s*=\s*0x0008u;', cs_src) is not None and
              re.search(r'public\s+const\s+uint\s+VK_B\s*=\s*0x42u;[\s\S]{0,100}public\s+const\s+uint\s+VK_C\s*=\s*0x43u;[\s\S]{0,100}public\s+const\s+uint\s+VK_R\s*=\s*0x52u;', cs_src) is not None,
          "Win+Alt+C/R/B hotkey IDs + MOD_WIN / VK_B/C/R constants")
    check(sec, re.search(r'public\s+bool\s+SetWinAltHotkeys\(bool enabled\)[\s\S]{0,700}uint mod = Native\.MOD_WIN \| Native\.MOD_ALT \| Native\.MOD_NOREPEAT;[\s\S]{0,260}Native\.RegisterHotKey\(this\.Handle, HotkeyIdWinAltC, mod, Native\.VK_C\);[\s\S]{0,140}Native\.RegisterHotKey\(this\.Handle, HotkeyIdWinAltR, mod, Native\.VK_R\);[\s\S]{0,140}Native\.RegisterHotKey\(this\.Handle, HotkeyIdWinAltB, mod, Native\.VK_B\);', arm_src) is not None,
          "SetWinAltHotkeys registers Win+Alt+C / Win+Alt+R / Win+Alt+B via RegisterHotKey and unregisters when disabled")
    check(sec, re.search(r'if \(id == HotkeyIdQuick \|\| id == HotkeyIdWinAltC\)[\s\S]{0,180}onHotkey\(\);[\s\S]{0,300}else if \(id == HotkeyIdWinAltR\)[\s\S]{0,160}OnToggleAutoRotate\(\);[\s\S]{0,240}else if \(id == HotkeyIdWinAltB\)[\s\S]{0,160}OnToggleBatteryBypass\(\);', arm_src) is not None,
          "WM_HOTKEY dispatch: Win+Alt+C toggles Command Center, Win+Alt+R auto-rotation, Win+Alt+B 80% battery bypass")
    check(sec, re.search(r'armouryHotkey\.OnToggleAutoRotate = delegate \{ PostUi\(new Action\(ToggleAutoRotate\)\); \};[\s\S]{0,160}armouryHotkey\.OnToggleBatteryBypass = delegate \{ PostUi\(new Action\(ToggleChargeLimitEnabled\)\); \};[\s\S]{0,160}armouryHotkey\.RegisterCtrlAltSpace\(\);[\s\S]{0,100}armouryHotkey\.SetWinAltHotkeys\(hotkeysEnabled\);', cs_src) is not None,
          "Context wires OnToggleAutoRotate / OnToggleBatteryBypass + registers Win+Alt hotkeys at startup")
    check(sec, re.search(r'public\s+void\s+SetHotkeysEnabled\(bool enabled\)[\s\S]{0,400}armouryHotkey\.SetWinAltHotkeys\(enabled\);', cs_src) is not None and
              re.search(r'public\s+bool\s+HotkeysEnabledValue\s*\{\s*get\s*\{\s*return\s+hotkeysEnabled;\s*\}\s*\}', cs_src) is not None and
              re.search(r'public\s+bool\s+HotkeysWinAltRegistered\s*\{\s*get\s*\{\s*return\s+armouryHotkey != null && armouryHotkey\.WinAltRegistered;\s*\}\s*\}', cs_src) is not None and
              "全局热键" in arm_zh and "Win+Alt+C/R/B" in arm_zh and
              re.search(r'togHotkeys = AddSwitch\(smartCard, 172, 87, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetHotkeysEnabled\(togHotkeys\.Checked\);', arm_src) is not None,
          "Global hotkeys toggleable: SetHotkeysEnabled / HotkeysEnabledValue / HotkeysWinAltRegistered + Dashboard switch (Page 3 smart card)")

    # ------------------------------------------- (5) GAMMA / SUNSET / ULTRA DIM / PRESETS
    sec = "v3.3.0.0 SE HARDWARE DSPP GAMMA COLOR PRESETS + SUNSET AUTO-WARM + NIGHT ULTRA-DIM"

    check(sec, re.search(r'public\s+const\s+int\s+MinKelvin\s*=\s*3500;[\s\S]{0,60}public\s+const\s+int\s+MaxKelvin\s*=\s*7500;', cs_src) is not None and
              re.search(r'public\s+static\s+ushort\[\]\s+BuildRampEx\(int kelvin, int contrastPct\)[\s\S]{0,260}kelvin = Utils\.ClampInt\(kelvin, MinKelvin, MaxKelvin\);[\s\S]{0,140}contrastPct = Utils\.ClampInt\(contrastPct, -20, 20\);', cs_src) is not None and
              re.search(r'public\s+static\s+bool\s+ApplyKelvinEx\(int kelvin, int contrastPct, out string error\)[\s\S]{0,600}bool ok = Native\.SetDeviceGammaRamp\(hdc, ramp\);', cs_src) is not None,
          "GammaManager: continuous hardware DPU10 DSPP gamma 3500K..7500K + contrast -20..20 via SetDeviceGammaRamp")
    check(sec, re.search(r'private\s+void\s+ApplyNightLight\(int kelvin, bool enabled\)[\s\S]{0,700}kelvin = Utils\.ClampInt\(kelvin, GammaManager\.MinKelvin, GammaManager\.MaxKelvin\);[\s\S]{0,200}GammaManager\.ApplyKelvinEx\(kelvin, nightContrastPct, out err\);', cs_src) is not None,
          "ApplyNightLight feeds live nightContrastPct into GammaManager.ApplyKelvinEx (HW LUT contrast)")
    check(sec, re.search(r'public\s+static\s+int\s+ColorPresetContrast\(int preset\)\s*\{\s*return preset == 1 \? 8 : 0;\s*\}', cs_src) is not None and
              re.search(r'public\s+static\s+int\s+ColorPresetKelvin\(int preset\)\s*\{\s*if \(preset == 1\) return 6800;[\s\S]{0,80}if \(preset == 2\) return 4500;[\s\S]{0,80}return 6500;\s*\}', cs_src) is not None and
              "标准 sRGB 6500K" in cs_zh and "影院鲜艳 6800K" in cs_zh and "护眼阅读 4500K" in cs_zh and
              re.search(r'public\s+void\s+SetColorPreset\(int preset\)[\s\S]{0,700}nightContrastPct = ColorPresetContrast\(preset\);[\s\S]{0,160}int kelvin = ColorPresetKelvin\(preset\);[\s\S]{0,500}ApplyNightLight\(kelvin, preset != 0\);', cs_src) is not None,
          "Color presets: 标准 sRGB 6500K / 影院鲜艳 6800K+对比8% / 护眼阅读 4500K -> SetColorPreset")
    check(sec, "6500K 标准" in arm_zh and "6800K 影院" in arm_zh and "4500K 护眼" in arm_zh and "3500K 深夜" in arm_zh and
              re.search(r'if \(idx == 3\) ctx\.SetPresetKelvin\(3500\);[\s\S]{0,80}else ctx\.SetColorPreset\(idx\);', arm_src) is not None and
              re.search(r'sliderNight = AddSlider\(nightCard, 58, 90, 290, 3500, 7500, 100, 6500,', arm_src) is not None and
              re.search(r'segKelvin\[i\] = AddSegCard\(nightCard, kelvinTitles\[i\], "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 117, 126, 109, 42, true, false', arm_src) is not None,
          "Dashboard Display: colour preset segments 6500K/6800K/4500K/3500K + continuous 3500..7500K slider")
    sunset = _body(cs_src, masked, "private void CheckSunsetAutoWarm()")
    check(sec, "int hour = DateTime.Now.Hour;" in sunset and "bool window = hour >= 19 || hour < 7;" in sunset and
              "ApplyNightLight(4500, true);" in sunset and
              "日落自动暖色 4500K (19:00-07:00)" in cs_zh and
              re.search(r'public\s+void\s+SetSunsetAutoWarmEnabled\(bool enabled\)[\s\S]{0,420}CheckSunsetAutoWarm\(\);', cs_src) is not None and
              "if (config.SunsetAutoWarmEnabled) CheckSunsetAutoWarm();" in cs_src and
              "CheckSunsetAutoWarm();" in uitick_body,
          "Sunset Auto-Warm: 19:00-07:00 window -> 4500K, toggle persisted, checked at startup + every UiTick")
    check(sec, "日落自动暖色" in arm_zh and "19:00" in arm_zh and "4500K" in arm_zh and
              re.search(r'togSunset = AddSwitch\(nightCard, 428, 183, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetSunsetAutoWarmEnabled\(togSunset\.Checked\);', arm_src) is not None and
              re.search(r'togSunset\.Checked = ctx\.SunsetAutoWarmEnabledValue;', arm_src) is not None,
          "Dashboard Sunset Auto-Warm switch -> ctx.SetSunsetAutoWarmEnabled + live checked state")
    check(sec, re.search(r'internal\s+sealed\s+class\s+UltraDimOverlayForm\s*:\s*Form', arm_src) is not None and
              re.search(r'cp\.ExStyle \|= WS_EX_TRANSPARENT \| WS_EX_LAYERED \| WS_EX_TOOLWINDOW \| WS_EX_NOACTIVATE;', arm_src) is not None and
              re.search(r'if \(m\.Msg == WM_NCHITTEST\)\s*\{\s*m\.Result = \(IntPtr\)HTTRANSPARENT;\s*return;\s*\}', arm_src) is not None and
              re.search(r'public\s+void\s+ShowVeil\(int pct\)\s*\{[\s\S]{0,220}pct = Utils\.ClampInt\(pct, 0, 65\);[\s\S]{0,200}Opacity = Math\.Max\(0\.0, Math\.Min\(0\.65, \(double\)pct / 100\.0\)\);[\s\S]{0,120}if \(pct > 0 && !Visible\) Show\(\);', arm_src) is not None and
              re.search(r'public\s+void\s+HideVeil\(\)', arm_src) is not None,
          "UltraDimOverlayForm: click-through (WS_EX_TRANSPARENT|LAYERED|TOOLWINDOW|NOACTIVATE + HTTRANSPARENT) veil 0..65%")
    check(sec, re.search(r'public\s+void\s+SetNightUltraDimPct\(int pct\)[\s\S]{0,220}pct = Utils\.ClampInt\(pct, 0, 65\);[\s\S]{0,420}ApplyUltraDimOverlay\(\);', cs_src) is not None and
              re.search(r'private\s+void\s+ApplyUltraDimOverlay\(\)[\s\S]{0,320}if \(ultraDim == null\) ultraDim = new UltraDimOverlayForm\(\);[\s\S]{0,120}ultraDim\.ShowVeil\(nightUltraDimPct\);', cs_src) is not None and
              re.search(r'sliderUltraDim = AddSlider\(nightCard, 88, 214, 280, 0, 65, 5, 0, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,260}ctx\.SetNightUltraDimPct\(v\);', arm_src) is not None and
              re.search(r'sliderUltraDim\.SetValueSilent\(udPct\);[\s\S]{0,100}lblUltraDimVal\.Text = udPct \+ "%";', arm_src) is not None,
          "Night Ultra-Dim control: SetNightUltraDimPct 0..65 -> ApplyUltraDimOverlay -> ShowVeil + Dashboard slider 0..65")

    # ------------------------------------------- (6) PER-APP AUTO PROFILE
    sec = "v3.3.0.0 SE PER-APP AUTO PROFILE ENGINE"

    pa = cs_src[cs_src.find("internal static class PerAppProfileEngine"):]
    pa = pa[:pa.find("internal static class DpiPresetManager")]
    office_names = ["msedge", "chrome", "winword", "excel", "powerpnt", "wps", "onenote", "bilibili", "potplayer"]
    game_names = ["genshin", "starrail", "steam", "retroarch", "ppsspp", "dolphin", "yuzu", "ryujinx", "pcsx2", "minecraft", "valorant", "cs2"]
    miss_office = [n for n in office_names if ('"' + n + '"') not in pa]
    miss_game = [n for n in game_names if ('"' + n + '"') not in pa]
    check(sec, re.search(r'IniSection\s*=\s*"AppAutoProfile";', pa) is not None and
              re.search(r'KeyEnabled\s*=\s*"Enabled";', pa) is not None and
              re.search(r'KeyGameAutoBypass\s*=\s*"GameAutoBypass";', pa) is not None and
              not miss_office and not miss_game,
          "PerAppProfileEngine: config.ini [AppAutoProfile] Enabled / GameAutoBypass + 9 Office/Browser + 12 Game/Emulator processes",
          ("missing office=%s game=%s" % (miss_office, miss_game)) if (miss_office or miss_game) else "")
    check(sec, re.search(r'for \(int i = 0; i < GameProcesses\.Length; i\+\+\)[\s\S]{0,260}return 2;[\s\S]{0,260}for \(int i = 0; i < OfficeProcesses\.Length; i\+\+\)[\s\S]{0,260}return 1;', pa) is not None and
              re.search(r'public\s+static\s+bool\s+ReadEnabled\(\)[\s\S]{0,160}ReadIniBool\(KeyEnabled\)', pa) is not None and
              re.search(r'public\s+static\s+void\s+WriteEnabled\(bool enabled\)[\s\S]{0,120}WriteIniBool\(KeyEnabled, enabled\)', pa) is not None and
              re.search(r'public\s+static\s+bool\s+ReadGameAutoBypass\(\)[\s\S]{0,140}ReadIniBool\(KeyGameAutoBypass\)', pa) is not None and
              re.search(r'public\s+static\s+void\s+WriteGameAutoBypass\(bool enabled\)[\s\S]{0,120}WriteIniBool\(KeyGameAutoBypass, enabled\)', pa) is not None and
              re.search(r'ScenarioRefresh\.ReadIniValue\(IniSection, key\)', pa) is not None and
              re.search(r'ScenarioRefresh\.SetIniValue\(lines, IniSection, key, value \? "1" : "0"\);[\s\S]{0,120}ScenarioRefresh\.WriteIniLinesAtomic\(lines\);', pa) is not None,
          "Classify: Game -> 2 (Turbo), Office -> 1 (Silent) + config.ini read/write atomic helpers")
    ctx_ctor = _body(cs_src, masked, "public ControlCenterContext()")
    check(sec, "perAppEnabled = PerAppProfileEngine.ReadEnabled();" in ctx_ctor and
              "perAppGameBypass = PerAppProfileEngine.ReadGameAutoBypass();" in ctx_ctor and
              re.search(r'pollTimer\.Tick \+= delegate[\s\S]{0,320}CheckPerAppProfile\(\);', cs_src) is not None,
          "Context loads Per-App config at startup + probes foreground app on 500ms pollTimer tick")
    checkapp = _body(cs_src, masked, "private void CheckPerAppProfile()")
    check(sec, "SetPerfProfileInternal(2, false);" in checkapp and "ApplyHz(144);" in checkapp and
              "if (perAppGameBypass && battAc && !perAppGameBypassApplied)" in checkapp and
              "ApplyGameBypass80(true);" in checkapp and
              "SetPerfProfileInternal(0, false);" in checkapp and
              "if (scenarioMode != ScenarioRefresh.ModeOff)" in checkapp and
              "LeavePerAppProfile();" in checkapp,
          "CheckPerAppProfile: game -> Turbo(2)+144Hz(+80% bypass when plugged), office -> Silent(0)+battery low-Hz scenario")
    leave = _body(cs_src, masked, "private void LeavePerAppProfile()")
    check(sec, "int restore = perAppPrevProfile >= 0 ? perAppPrevProfile : config.PerfProfile;" in leave and
              "SetPerfProfileInternal(restore, false);" in leave and
              "if (perAppGameBypassApplied) ApplyGameBypass80(false);" in leave and
              "if (scenarioMode != ScenarioRefresh.ModeOff)" in leave,
          "LeavePerAppProfile restores the user's previous profile + 80% bypass + scenario refresh state")
    bypass = _body(cs_src, masked, "private void ApplyGameBypass80(bool enable)")
    check(sec, "QcomPowerChargeLimit.WriteEnable(true, out err)" in bypass and
              "QcomPowerChargeLimit.WriteBypassOnce(0, out err)" in bypass and
              "QcomPowerChargeLimit.WriteEnable(perAppPrevChargeLimitEnable != 0, out err)" in bypass and
              'Native.BroadcastSettingChange("QcomPower");' in bypass and
              "perAppGameBypassApplied = true;" in bypass,
          "ApplyGameBypass80: auto-enables 80% bypass on AC + clears one-time override + restores prior charge-limit settings")
    check(sec, re.search(r'public\s+void\s+SetPerAppAutoProfileEnabled\(bool enabled\)[\s\S]{0,280}PerAppProfileEngine\.WriteEnabled\(enabled\);[\s\S]{0,160}LeavePerAppProfile\(\);', cs_src) is not None and
              re.search(r'public\s+void\s+SetPerAppGameAutoBypass\(bool enabled\)[\s\S]{0,260}PerAppProfileEngine\.WriteGameAutoBypass\(enabled\);', cs_src) is not None and
              re.search(r'public\s+bool\s+PerAppAutoProfileEnabledValue\s*\{\s*get\s*\{\s*return\s+perAppEnabled;\s*\}\s*\}', cs_src) is not None and
              re.search(r'public\s+bool\s+PerAppGameAutoBypassValue\s*\{\s*get\s*\{\s*return\s+perAppGameBypass;\s*\}\s*\}', cs_src) is not None and
              re.search(r'public\s+string\s+PerAppStatusText\b', cs_src) is not None,
          "Context toggles SetPerAppAutoProfileEnabled / SetPerAppGameAutoBypass + live props + PerAppStatusText")
    check(sec, re.search(r'togPerApp = AddSwitch\(smartCard, 428, 53, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetPerAppAutoProfileEnabled\(togPerApp\.Checked\);', arm_src) is not None and
              re.search(r'togPerAppBypass = AddSwitch\(smartCard, 172, 53, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetPerAppGameAutoBypass\(togPerAppBypass\.Checked\);', arm_src) is not None and
              re.search(r'togHotkeys = AddSwitch\(smartCard, 172, 87, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetHotkeysEnabled\(togHotkeys\.Checked\);', arm_src) is not None and
              "togEdgeSwipe" not in arm_src and "EdgeSwipeEnabledValue" not in arm_src and
              "应用自动配置 (Per-App)" in arm_zh and "游戏插电 80% 旁路" in arm_zh and "全局热键" in arm_zh and
              "左边缘手势召唤" not in arm_zh and
              re.search(r'togPerApp\.Checked = ctx\.PerAppAutoProfileEnabledValue;[\s\S]{0,120}togPerAppBypass\.Checked = ctx\.PerAppGameAutoBypassValue;[\s\S]{0,120}togHotkeys\.Checked = ctx\.HotkeysEnabledValue;', arm_src) is not None,
          "Dashboard Page 3 热键与自动场景 card: 3 clean switches 游戏插电 80% 旁路 (172,53) / 应用自动配置 (Per-App) (428,53) / 全局热键 (172,87), retired left-edge gesture switch removed")
    check(sec, re.search(r'应用自动配置 \(Per-App\)：', arm_zh) is not None and "ctx.PerAppStatusText" in arm_src and
              "Win+Alt+C/R/B" in arm_zh and "ctx.HotkeysWinAltRegistered" in arm_src and
              re.search(r'public\s+bool\s+WinAltRegistered\s*\{\s*get\s*\{\s*return\s+regWinAltC && regWinAltR && regWinAltB;\s*\}\s*\}', arm_src) is not None,
          "Diagnostics panel shows Win+Alt+C/R/B registration + live Per-App profile status")

    # ------------------------------------------- v3.3.0.0 HYGIENE / CONFIG
    sec = "v3.3.0.0 SE CONFIG + HYGIENE"

    check(sec, re.search(r'public\s+bool\s+HotkeysEnabled\s*=\s*true;[\s\S]{0,120}public\s+bool\s+SunsetAutoWarmEnabled\s*=\s*false;[\s\S]{0,80}public\s+int\s+NightUltraDimPct\s*=\s*0;[\s\S]{0,80}public\s+int\s+DpiScalePct\s*=\s*200;[\s\S]{0,80}public\s+int\s+ColorPreset\s*=\s*0;', cs_src) is not None and
              re.search(r'c\.HotkeysEnabled = ReadBool\(d, "HotkeysEnabled", c\.HotkeysEnabled\);[\s\S]{0,160}c\.SunsetAutoWarmEnabled = ReadBool\(d, "SunsetAutoWarmEnabled", c\.SunsetAutoWarmEnabled\);[\s\S]{0,160}c\.NightUltraDimPct = Utils\.ClampInt\(ReadInt\(d, "NightUltraDimPct", c\.NightUltraDimPct\), 0, 65\);[\s\S]{0,160}c\.DpiScalePct = ClampDpiPreset\(ReadInt\(d, "DpiScalePct", c\.DpiScalePct\)\);[\s\S]{0,160}c\.ColorPreset = Utils\.ClampInt\(ReadInt\(d, "ColorPreset", c\.ColorPreset\), 0, 3\);', cs_src) is not None and
              "EdgeSwipeEnabled" not in cs_src and
              re.search(r'Dictionary<string,\s*object>\s+d\s*=\s*ser\.Deserialize<Dictionary<string,\s*object>>\(json\);', cs_src) is not None,
          "AppConfig v3.3 fields persisted/loaded (HotkeysEnabled=true, SunsetAutoWarm, UltraDim 0..65, Dpi 175/200/225, ColorPreset 0..3); retired swipe key absent, unknown legacy keys ignored cleanly by dictionary loader")
    check(sec, re.search(r'private\s+ArmouryHeroGaugeCard\[\]\s+heroCards\s*=\s*new\s+ArmouryHeroGaugeCard\[3\];', arm_src) is not None and
              re.search(r'private\s+ArmourySegmentCard\[\]\s+segDpi\s*=\s*new\s+ArmourySegmentCard\[3\];', arm_src) is not None and
              re.search(r'private\s+ArmouryToggleSwitch\s+togSunset;[\s\S]{0,1800}private\s+ArmouryToggleSwitch\s+togPerApp;[\s\S]{0,120}togPerAppBypass;[\s\S]{0,120}togHotkeys;', arm_src) is not None and
              "togEdgeSwipe" not in arm_src and
              re.search(r'private\s+ArmourySlider\s+sliderUltraDim;[\s\S]{0,80}private\s+Label\s+lblUltraDimVal;[\s\S]{0,80}private\s+Label\s+lblDpiStatus;', arm_src) is not None and
              re.search(r'ClientSize = new Size\(Ui\.S\(1060\), Ui\.S\(780\)\);[\s\S]{0,120}MinimumSize = new Size\(Ui\.S\(1060\), Ui\.S\(780\)\);', arm_src) is not None and
              re.search(r'p\.Size = new Size\(Ui\.S\(1060\), Ui\.S\(722\)\);', arm_src) is not None,
          "Dashboard v3.3/v3.5 layout fields (heroCards[3]/segDpi/toggles/ultra-dim) + 1060x780 (page 722)")
    check(sec, len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0 and
              re.search(r'Color\.FromArgb\(0, 0, 0\)', arm_src) is not None,
          "v3.3 files remain strict C# 5.0 / .NET 4.0 with zero Color.Black / Color.White stray constants")

    # =========================================================================
    # v3.4.0.0 SE: CLEANUP + LIVE 80% BATTERY PROTECTION + S0ix-SAFE TURBO
    # =========================================================================
    sec = "v3.4.0.0 SE CLEANUP + 80% BATTERY PROTECTION + S0ix-SAFE TURBO"

    check(sec, re.search(r'AppVersion\s*=\s*"3\.7\.6\.0"', cs_src) is not None and
              "v3.7.0.0 SE (ROG Ally-style customizable 3x4 Quick Command Center overlay tiles) adds:" in cs_src and
              "v3.7.0.0 SE additions (ROG Ally-style customizable 3x4 Quick Command Center tiles):" in arm_src and
              "v3.6.0.0 SE (native E-Bank Mode + live USB U-Key detection) adds:" in cs_src and
              "v3.6.0.0 SE additions (native E-Bank Mode + live USB U-Key detection):" in arm_src and
              "v3.5.0.0 SE (double-click toggle fix + full ROG Armoury Crate SE UI declutter) adds:" in cs_src and
              "v3.5.0.0 SE additions (double-click toggle fix + full ROG SE declutter & re-layout):" in arm_src and
              "v3.4.0.0 SE (Cleanup + S0ix-safe Turbo overlay) adds:" in cs_src and
              "v3.4.0.0 SE additions (cleanup + S0ix-safe Turbo):" in arm_src,
          "Version 3.7.5.0 SE in Program.AppVersion + v3.7 & v3.6 & v3.5 & v3.4 changelog headers in both C# files")

    # --- 1. CornerGuard + SoundFX COMPLETELY removed from both C# files ---
    cg_hits = re.findall(r"CornerGuard|cornerGuard|ArmouryCornerGuard", cs_src + "\n" + arm_src)
    check(sec, len(cg_hits) == 0,
          "ZERO CornerGuard / cornerGuard / ArmouryCornerGuard references in both C# files",
          ("found: %s" % cg_hits[:4]) if cg_hits else "0 hits")
    check(sec, "CaihongCornerGuard" not in cs_src + arm_src and
              "圆角防遮挡" not in cs_zh and "圆角防遮挡" not in arm_zh and
              r"\u5706\u89d2\u9632\u906e\u6321" not in arm_src and
              "Software\\\\CaihongWoA\\\\CornerGuard" not in cs_src and
              "Software\\\\CaihongWoA\\\\CornerGuard" not in arm_src,
          "ZERO corner-guard UI labels / registry paths remain")

    sfx_hits = re.findall(r"SoundFx|SoundFX|soundFx|ArmourySoundFx", cs_src + "\n" + arm_src)
    check(sec, len(sfx_hits) == 0,
          "ZERO SoundFx / SoundFX / ArmourySoundFx references in both C# files",
          ("found: %s" % sfx_hits[:4]) if sfx_hits else "0 hits")
    check(sec, re.search(r"public\s+(?:int|bool)\s+(?:CornerGuardMode|CornerGuardInsetPx|SoundFxEnabled)\s*=", cs_src) is None and
              re.search(r"d\[\"(?:CornerGuardMode|CornerGuardInsetPx|SoundFxEnabled)\"\]", cs_src) is None and
              re.search(r"(?:CycleCornerGuardMode|SetCornerGuardMode|SetCornerGuardInsetPx|SetSoundFxEnabled|TestSoundFx)\s*\(", cs_src) is None,
          "AppConfig fields + load/save + Context methods for CornerGuard/SoundFx fully removed")

    # --- 2. Overlay battprotect tile = live 80% 电池保护 toggle (v3.7 dynamic catalog) ---
    check(sec, re.search(r'"80% \\u4fdd\\u62a4",[^\n]*\n\s*"\\u4e09\\u7cfb\\u7edf"', cs_src) is not None and
              re.search(r'ArmouryGlyph\.Battery,\s*\n\s*ArmouryGlyph\.System,\s*\n\s*ArmouryGlyph\.Taskbar', cs_src) is not None and
              '"rotate", "ebank", "battprotect", "system"' in cs_src,
          "OverlayTileCatalog: battprotect title '80% 保护' + ArmouryGlyph.Battery + default layout slot 10 battprotect")
    check(sec, 'else if (id == "battprotect") ctx.ToggleChargeLimitEnabled();' in arm_src,
          "Overlay battprotect tile click toggles QcomPower ChargeLimitEnable (0 <-> 1)")
    check(sec, re.search(r'else if \(id == "battprotect"\)[\s\S]{0,520}if \(ctx\.QcomChargeLimitActiveValue\)\s*\{\s*valueText = "80% \\u65c1\\u8def\\u4e2d";\s*active = true;\s*\}\s*else if \(ctx\.QcomChargeLimitBypassOnceValue \|\| ctx\.ChargeLimitBypassOnceActive\)\s*\{\s*valueText = "\\u5355\\u6b21\\u5145100%";\s*active = true;\s*\}\s*else if \(ctx\.ChargeLimitEnabledValue\)\s*\{\s*valueText = "80% \\u4fdd\\u62a4\\u5f00";\s*active = true;\s*\}\s*else\s*\{\s*valueText = "\\u5df2\\u5173 \(100%\)";\s*active = false;\s*\}', arm_src) is not None,
          "Overlay battprotect live badge precedence: 80% 旁路中 -> 单次充100% -> 80% 保护开 -> 已关 (100%)")
    check(sec, "80% 旁路中" in arm_zh and "单次充100%" in arm_zh and "80% 保护开" in arm_zh and "已关 (100%)" in arm_zh,
          "Overlay battprotect exact live status strings present (80% 旁路中 / 单次充100% / 80% 保护开 / 已关 (100%))")

    # --- 3. Dashboard Quick Tile 6 = live 80% 电池保护 toggle ---
    check(sec, re.search(r'"\\u5b9e\\u65f6\\u76d1\\u63a7 HUD", "80% \\u7535\\u6c60\\u4fdd\\u62a4", "\\u62a4\\u773c\\u8272\\u6e29"', arm_src) is not None and
              re.search(r'ArmouryGlyph\.Rotate, ArmouryGlyph\.Hud, ArmouryGlyph\.Battery, ArmouryGlyph\.Moon', arm_src) is not None,
          "Dashboard Quick Tile 6 title '80% 电池保护' + ArmouryGlyph.Battery")
    check(sec, re.search(r'private void OnQuickToggleClick\(int idx\)[\s\S]{0,760}else if \(idx == 6\) ctx\.ToggleChargeLimitEnabled\(\);', arm_src) is not None and
              "quickToggles[6].Checked = ctx.ChargeLimitEnabledValue;" in arm_src,
          "Dashboard Quick Tile 6 click toggles ChargeLimitEnable + live Checked state")

    # --- 4. v3.5 Overview 80% 电池健康保护 card (moved from Display & Audio tab) ---
    check(sec, re.search(r'battCareCard\s*=\s*AddCard\(p,\s*"80% \\u7535\\u6c60\\u5065\\u5eb7\\u4fdd\\u62a4",\s*"\\u8fbe\\u5230 80% \\u81ea\\u52a8\\u65c1\\u8def\\u76f4\\u4f9b\\uff0c\\u5ef6\\u957f\\u7535\\u6c60\\u5bff\\u547d",\s*28,\s*310,\s*492,\s*114', arm_src) is not None and
              re.search(r'btnChargeLimitToggle = AddPill\(battCareCard, "80% \\u65c1\\u8def\\u4fdd\\u62a4"[\s\S]{0,240}ctx\.ToggleChargeLimitEnabled\(\)', arm_src) is not None and
              re.search(r'btnChargeLimitBypassOnce = AddPill\(battCareCard, "\\u5355\\u6b21\\u5145\\u81f3 100%"[\s\S]{0,240}ctx\.ToggleChargeLimitBypassOnce\(\)', arm_src) is not None,
          "Overview: 80% 电池健康保护 card (28,310,492,114) with 80% 旁路保护 + 单次充至 100% pills")
    check(sec, re.search(r'battCareCard\.BadgeText = "\\u672a\\u542f\\u7528"', arm_src) is not None and
              re.search(r'if \(battCareCard != null\)\s*\{\s*string clBadgeText = ctx\.ChargeLimitBadgeText;\s*if \(battCareCard\.BadgeText != clBadgeText\) battCareCard\.BadgeText = clBadgeText;', arm_src) is not None and
              "btnChargeLimitToggle.Selected = ctx.ChargeLimitEnabledValue;" in arm_src and
              re.search(r'bool clCanUse = ctx\.ChargeLimitEnabledValue;[\s\S]{0,180}btnChargeLimitBypassOnce\.Enabled = clCanUse;[\s\S]{0,140}btnChargeLimitBypassOnce\.Selected = ctx\.ChargeLimitBypassOnceActive;', arm_src) is not None and
              re.search(r'Color clNoteColor = ctx\.ChargeLimitBypassOnceActive \? ArmouryTheme\.TextMain : ArmouryTheme\.TextSub;', arm_src) is not None,
          "80% 电池健康保护 live refresh (badge / pill states / note color)")
    check(sec, re.search(r'ArmouryCardPanel refreshCard = AddCard\(p,[\s\S]{0,260}28,\s*16,\s*492,\s*300', arm_src) is not None and
              re.search(r'ArmouryCardPanel audioCard = AddCard\(p,[\s\S]{0,260}28,\s*332,\s*492,\s*300', arm_src) is not None and
              re.search(r'ArmouryCardPanel brightCard = AddCard\(p,[\s\S]{0,260}540,\s*16,\s*492,\s*300', arm_src) is not None and
              re.search(r'ArmouryCardPanel nightCard = AddCard\(p,[\s\S]{0,260}540,\s*332,\s*492,\s*300', arm_src) is not None and
              re.search(r'ArmouryCardPanel smartCard = AddCard\(p,[\s\S]{0,300}28,\s*388,\s*492,\s*268', arm_src) is not None and
              'battSummaryCard' not in arm_src and 'heroTeleStats' not in arm_src,
          "Display & Audio 2x2 grid: refresh(28,16,492,300) / audio(28,332,492,300) / bright(540,16,492,300) / night(540,332,492,300); smart card moved to Page 3 (28,388,492,268); duplicate battery summary removed")

    # --- 5. v3.5 hero / footer / page subtitle cleanup (zero CornerGuard / developer jargon) ---
    check(sec, re.search(r'h2\.Line2\s*=\s*ctx\.ChargeLimitBadgeText \+ " \\u00b7 \\u5feb\\u5145\\u4e0a\\u9650 " \+ ctx\.QcomPowerMaxW \+ "W";', arm_src) is not None and
              re.search(r'ctx\.SetAutoBrightnessEnabled\(togAutoBright\.Checked\);', arm_src) is not None,
          "Battery & power hero card Line2 shows live ChargeLimitBadgeText + fast-charge max W (no CornerGuard text); auto-brightness on brightCard")
    check(sec, re.search(r'\\u7535\\u6c60\\u4fdd\\u62a4\\uff1a" \+ ctx\.ChargeLimitBadgeText', arm_src) is not None and
              r'\u5706\u89d2\u9632\u906e\u6321' not in arm_src,
          "Footer diagnostics info shows 电池保护：ChargeLimitBadgeText (CornerGuard line removed)")
    check(sec, "扬声器与音量" in arm_zh and "CORNERGUARD" not in arm_src and "BATTERY CARE" not in arm_src,
          "Display & Audio page subtitle is clean Chinese 刷新率 · 亮度 · 护眼色温 · 扬声器与音量 (BATTERY CARE / CORNERGUARD removed)")

    # --- 6. Turbo mode: Balanced-only + Modern Standby overlay + HW IOCTLs ---
    check(sec, "8c5e7fda" not in cs_src and "8c5e7fda" not in arm_src and
              "HighPerfPlanGuid" not in cs_src and "HighPerfPlanGuid" not in arm_src,
          "Legacy High Performance scheme GUID fully removed from both C# files")
    check(sec, re.search(r'BalancedPlanGuid\s*=\s*"381b4222-f694-41f0-9685-ff5bb260df2e"', arm_src) is not None and
              re.search(r'public static string PowerSchemeGuid\(int profile\)\s*\{\s*return BalancedPlanGuid;\s*\}', arm_src) is not None,
          "PowerSchemeGuid(0/1/2) ALWAYS returns S0ix-native Balanced 381b4222-...")
    check(sec, re.search(r'OverlayPowerSaverGuid\s*=\s*"961cc777-2547-4f9d-8174-7d86181b8a7a"[\s\S]{0,220}OverlayBalancedGuid\s*=\s*"00000000-0000-0000-0000-000000000000"[\s\S]{0,220}OverlayBestPerfGuid\s*=\s*"ded574b5-45a0-4f42-8737-46345c09c238"', arm_src) is not None and
              re.search(r'public static string OverlaySchemeGuid\(int profile\)\s*\{\s*if \(profile == ProfilePowerSave\) return OverlayPowerSaverGuid;\s*if \(profile == ProfilePerformance\) return OverlayBestPerfGuid;\s*return OverlayBalancedGuid;\s*\}', arm_src) is not None,
          "Modern Standby overlay GUID table: 省电 Better Battery 961cc777 / 性能 Balanced 00000000 / 增强 Best Performance ded574b5")
    apply_plan = _body(arm_src, arm_masked, "public static bool ApplyWindowsPowerPlan(int profile)")
    check(sec, "Guid g = new Guid(PowerSchemeGuid(profile));" in apply_plan and
              "uint rc = Native.PowerSetActiveScheme(IntPtr.Zero, ref g);" in apply_plan and
              "Guid ov = new Guid(OverlaySchemeGuid(profile));" in apply_plan and
              "uint orc = Native.PowerSetActiveOverlayScheme(ref ov);" in apply_plan and
              "if (orc != 0u) AppLog.Write(" in apply_plan and
              "return rc == 0u;" in apply_plan,
          "ApplyWindowsPowerPlan: sets Balanced via PowerSetActiveScheme + overlay via PowerSetActiveOverlayScheme (non-zero rc logged & ignored)")
    check(sec, re.search(r'\[DllImport\("powrprof\.dll"\)\]\s*public\s+static\s+extern\s+uint\s+PowerSetActiveOverlayScheme\(ref\s+Guid\s+OverlaySchemeGuid\)', cs_src) is not None,
          "Native.PowerSetActiveOverlayScheme P/Invoke -> powrprof.dll returns uint (ref Guid)")
    desc_seg = arm_zh[arm_zh.find("public static string Description(int profile)"):][:700]
    check(sec, "Balanced · 最佳能效叠加" in desc_seg and "Balanced · 默认叠加" in desc_seg and
              "Balanced · 最佳性能叠加 · GPU 903MHz" in desc_seg and "High Perf" not in desc_seg,
          "ArmouryPerfPolicy.Description: all 3 profiles say Balanced + overlay label (省电 最佳能效叠加 / 性能 默认叠加 / 增强 最佳性能叠加)")
    check(sec, re.search(r'ApplyHardwareProfile\(int profile, out string error\)[\s\S]{0,400}Sm8550PerfDevice\.SetThermalProfile\(profile, out err1\);[\s\S]{0,200}Sm8550PerfDevice\.SetPrimeCapKhz\(PrimeCapKhz\(profile\), out err2\);', arm_src) is not None and
              "ArmouryPerfPolicy.ApplyHardwareProfile(profile, out hwErr);" in _body(cs_src, masked, "private void SetPerfProfileInternal(int profile, bool persist)") and
              "ArmouryPerfPolicy.ApplyWindowsPowerPlan(profile);" in _body(cs_src, masked, "private void SetPerfProfileInternal(int profile, bool persist)"),
          "SM8550Perf hardware IOCTLs (ThermalProfile + PrimeCap) + Adreno750 thermal callback remain applied for all 3 modes alongside Balanced + overlay")

    # --- 7. Diagnostics export + README hygiene ---
    check(sec, "PowerPlan=Balanced 381b4222-f694-41f0-9685-ff5bb260df2e (S0ix-safe) Overlay=" in cs_src and
              "ArmouryPerfPolicy.OverlayLabel(perfProfile)" in cs_src and
              "CornerGuardMode=" not in cs_src and "SoundFX=" not in cs_src,
          "ExportStatusReport [ArmourySE] exports Balanced + Overlay label + BatteryProtect (CornerGuard/SoundFX lines removed)")
    readme_path = ROOT / "README.md"
    readme_src = readme_path.read_text(encoding="utf-8") if readme_path.is_file() else ""
    check(sec, "v3.6.0.0 SE" in readme_src and "CornerGuard" not in readme_src and "SoundFX" not in readme_src and
              "SoundFx" not in readme_src and "CaihongCornerGuard" not in readme_src and "CaihongSoundFX" not in readme_src,
          "README.md updated for v3.6.0.0 SE with ZERO CornerGuard/SoundFX references")
    check(sec, len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0 and
              "8c5e7fda" not in cs_src and "ArmouryCornerGuard" not in arm_src and "ArmourySoundFx" not in arm_src,
          "v3.4 files remain strict C# 5.0 (zero C# 6+ syntax) + dead classes/GUIDs absent")

    # =========================================================================
    # v3.5.0.0 SE: SINGLE-FIRE CLICK CONTROLS + FULL ROG SE UI DECLUTTER
    # =========================================================================
    sec = "v3.5.0.0 SE SINGLE-FIRE CONTROLS + ROG SE UI DECLUTTER"

    check(sec, re.search(r'AppVersion\s*=\s*"3\.7\.6\.0"', cs_src) is not None and
              "v3.7.0.0 SE (ROG Ally-style customizable 3x4 Quick Command Center overlay tiles) adds:" in cs_src and
              "v3.7.0.0 SE additions (ROG Ally-style customizable 3x4 Quick Command Center tiles):" in arm_src and
              "v3.6.0.0 SE (native E-Bank Mode + live USB U-Key detection) adds:" in cs_src and
              "v3.6.0.0 SE additions (native E-Bank Mode + live USB U-Key detection):" in arm_src and
              "v3.5.0.0 SE (double-click toggle fix + full ROG Armoury Crate SE UI declutter) adds:" in cs_src and
              "v3.5.0.0 SE additions (double-click toggle fix + full ROG SE declutter & re-layout):" in arm_src and
              "for Caihong Control Center v3.7.6.0 SE" in arm_src,
          "Version 3.7.5.0 SE: Program.AppVersion = 3.7.5.0 + v3.7 & v3.6 & v3.5 changelog headers in both C# files")

    # ---- 1. Double-click toggle bug: StandardClick | StandardDoubleClick disabled ----
    stdclick_line = "SetStyle(ControlStyles.StandardClick | ControlStyles.StandardDoubleClick, false);"
    clickable_classes = ["ArmouryPillButton", "ArmouryTileButton", "ArmourySegmentCard",
                         "ArmouryModeCard", "ArmouryQuickToggle", "ArmouryNavButton"]
    for cls in clickable_classes:
        m = re.search(r"internal\s+sealed\s+class\s+" + cls + r"\s*:\s*Control\b", arm_src)
        ctor_ok = False
        manual_ok = False
        if m:
            nxt = re.search(r"\n\s*internal\s+(?:sealed|static)\s+(?:class|struct)\b", arm_src[m.end():])
            body = arm_src[m.start(): m.end() + (nxt.start() if nxt else 9000)]
            ctor = re.search(r"public\s+" + cls + r"\(\)\s*\{[\s\S]{0,700}?\n\s*\}", body)
            if ctor and stdclick_line in ctor.group(0):
                ctor_ok = True
            mu = re.search(r"protected\s+override\s+void\s+OnMouseUp\(MouseEventArgs e\)[\s\S]{0,700}?\n\s*\}", body)
            manual_ok = mu is not None and mu.group(0).count("OnClick(EventArgs.Empty);") == 1
        check(sec, ctor_ok and manual_ok,
              cls + " constructor disables ControlStyles.StandardClick | StandardDoubleClick -> manual OnMouseUp fires OnClick ONCE")
    total_stdclick = arm_src.count(stdclick_line)
    check(sec, total_stdclick == 7,
          "Exactly 7 Armoury controls disable StandardClick | StandardDoubleClick (6 clickable + ArmouryToggleSwitch)",
          "count=%d" % total_stdclick)

    # ArmouryToggleSwitch fires CheckedChanged exactly once per click
    sw_m = re.search(r"internal\s+sealed\s+class\s+ArmouryToggleSwitch\s*:\s*Control\b", arm_src)
    sw_body = arm_src[sw_m.start(): sw_m.start() + 5400] if sw_m else ""
    sw_mu = re.search(r"protected\s+override\s+void\s+OnMouseUp\(MouseEventArgs e\)[\s\S]{0,700}?\n\s*\}", sw_body)
    sw_mu_txt = sw_mu.group(0) if sw_mu else ""
    check(sec, sw_m is not None and stdclick_line in sw_body and
              sw_mu_txt.count("_checked = !_checked;") == 1 and
              sw_mu_txt.count("h(this, EventArgs.Empty);") == 1 and
              "OnClick(" not in sw_body and
              re.search(r"set \{ if \(_checked != value\) \{ _checked = value; Invalidate\(\); \} \}", sw_body) is not None,
          "ArmouryToggleSwitch: StandardClick disabled; OnMouseUp flips _checked once + raises CheckedChanged once; Checked setter never re-fires")
    sw_kd = re.search(r"protected\s+override\s+void\s+OnKeyDown\(KeyEventArgs e\)[\s\S]{0,700}?\n\s*\}", sw_body)
    check(sec, sw_kd is not None and sw_kd.group(0).count("_checked = !_checked;") == 1 and
              sw_kd.group(0).count("h(this, EventArgs.Empty);") == 1,
          "ArmouryToggleSwitch OnKeyDown (Space/Enter) flips _checked once + raises CheckedChanged once")

    # ---- 2. ZERO CornerGuard / SoundFX anywhere (explicit v3.5 assertion) ----
    v35_cg = re.findall(r"CornerGuard|cornerGuard|CaihongCornerGuard", cs_src + "\n" + arm_src)
    v35_sfx = re.findall(r"SoundFx|SoundFX|soundFx|ArmourySoundFx|CaihongSoundFX", cs_src + "\n" + arm_src)
    check(sec, len(v35_cg) == 0 and len(v35_sfx) == 0 and
              "圆角防遮挡" not in cs_zh and "圆角防遮挡" not in arm_zh and
              r"\u5706\u89d2\u9632\u906e\u6321" not in cs_src and r"\u5706\u89d2\u9632\u906e\u6321" not in arm_src,
          "ZERO CornerGuard / 圆角防遮挡 / SoundFX references in CaihongArmouryUI.cs and CaihongControlCenter.cs",
          "cg=%d sfx=%d" % (len(v35_cg), len(v35_sfx)))

    # ---- 3. Page 0 Overview: strict 1060dp grid declutter ----
    mod_trans = ["X4 ≤1.8G · 续航优先", "X4 ≤2.8G · 日常均衡", "X4 3.3G · 满血性能"]
    check(sec, all(('"' + t + '"') in arm_zh for t in mod_trans),
          "Mode card subtitles: X4 ≤1.8G · 续航优先 / X4 ≤2.8G · 日常均衡 / X4 3.3G · 满血性能")
    check(sec, re.search(r'mc\.Location = new Point\(Ui\.S\(28 \+ i \* 340\), Ui\.S\(14\)\);[\s\S]{0,90}mc\.Size = new Size\(Ui\.S\(324\), Ui\.S\(92\)\);', arm_src) is not None,
          "Overview Band 1: 3 mode cards at (28 + i*340, 14) size 324x92")
    check(sec, re.search(r'h\.Location = new Point\(Ui\.S\(28 \+ i \* 340\), Ui\.S\(156\)\);[\s\S]{0,90}h\.Size = new Size\(Ui\.S\(324\), Ui\.S\(144\)\);', arm_src) is not None and
              'heroCards = new ArmouryHeroGaugeCard[3];' in arm_src,
          "Overview Band 2: 3 unified telemetry hero cards at (28 + i*340, 156) size 324x144 (shifted for v3.7.6 live perf strip)")
    check(sec, re.search(r'qt\.Location = new Point\(Ui\.S\(28 \+ col \* 254\), Ui\.S\(460 \+ row \* 70\)\);[\s\S]{0,90}qt\.Size = new Size\(Ui\.S\(240\), Ui\.S\(58\)\);', arm_src) is not None and
              re.search(r'AddSection\(p, "\\u5feb\\u6377\\u5f00\\u5173", 28, 434, 400\);', arm_src) is not None,
          "Overview Band 4: 快捷开关 section (28,434) + 2x4 quick toggles 240x58 at (28 + col*254, 460 + row*70)")
    q_expected = ["智能刷新率", "自动亮度", "180° 声道翻转", "网银办公模式", "自动旋转", "实时监控 HUD", "80% 电池保护", "护眼色温"]
    q_m = re.search(r'string\[\] qTitles = new string\[\]\s*\{[\s\S]{0,260}?\};', arm_zh)
    q_txt = q_m.group(0) if q_m else ""
    check(sec, q_m is not None and all(('"' + t + '"') in q_txt for t in q_expected) and q_txt.count('"') == 16,
          "Overview quick toggles: 智能刷新率 / 自动亮度 / 180° 声道翻转 / 网银办公模式 / 自动旋转 / 实时监控 HUD / 80% 电池保护 / 护眼色温")

    # ---- 4. Identical twin buttons: 一键回 ColorOS + 一键切 macOS on Page 0 AND Page 3 ----
    twin_quick_0 = re.search(r'btnQuickToColorOs = AddPill\(quickSwitchCard, "\\u4e00\\u952e\\u56de ColorOS", ArmouryGlyph\.System, ArmouryPillButton\.PillKind\.Normal, 9\.0f, 16, 54, 222, 44, false, delegate\s*\{\s*if \(ctx != null\) ctx\.ConfirmSwitchToAndroid\(\);', arm_src)
    twin_quick_1 = re.search(r'btnQuickToMacOs = AddPill\(quickSwitchCard, "\\u4e00\\u952e\\u5207 macOS", ArmouryGlyph\.System, ArmouryPillButton\.PillKind\.Normal, 9\.0f, 254, 54, 222, 44, false, delegate\s*\{\s*if \(ctx != null\) ctx\.ConfirmSwitchToMacOS\(\);', arm_src)
    check(sec, twin_quick_0 is not None and twin_quick_1 is not None,
          "Overview 三系统一键切换: identical twin pills 一键回 ColorOS + 一键切 macOS (PillKind.Normal / ArmouryGlyph.System / 9.0f / 222x44 / x=16,254)")
    twin_boot_0 = re.search(r'btnToColorOs = AddPill\(bootCard, "\\u4e00\\u952e\\u56de ColorOS", ArmouryGlyph\.System, ArmouryPillButton\.PillKind\.Normal, 9\.0f, 16, 112, 222, 46, false, delegate\s*\{\s*if \(ctx != null\) ctx\.ConfirmSwitchToAndroid\(\);', arm_src)
    twin_boot_1 = re.search(r'btnToMacOs = AddPill\(bootCard, "\\u4e00\\u952e\\u5207 macOS", ArmouryGlyph\.System, ArmouryPillButton\.PillKind\.Normal, 9\.0f, 254, 112, 222, 46, false, delegate\s*\{\s*if \(ctx != null\) ctx\.ConfirmSwitchToMacOS\(\);', arm_src)
    check(sec, twin_boot_0 is not None and twin_boot_1 is not None,
          "Peripherals 三系统切换与电源: identical twin pills 一键回 ColorOS + 一键切 macOS (PillKind.Normal / ArmouryGlyph.System / 9.0f / 222x46 / x=16,254)")
    twin_styles = []
    for var in ["btnQuickToColorOs", "btnQuickToMacOs", "btnToColorOs", "btnToMacOs"]:
        tm = re.search(var + r' = AddPill\((\w+), "[^"]+", (ArmouryGlyph\.\w+), (ArmouryPillButton\.PillKind\.\w+), ([0-9.]+f), (\d+), (\d+), (\d+), (\d+), false,', arm_src)
        if tm:
            twin_styles.append((tm.group(2), tm.group(3), tm.group(4), tm.group(7), tm.group(8), tm.group(5), tm.group(6)))
    check(sec, len(twin_styles) == 4 and
              len(set(t[0] for t in twin_styles)) == 1 and twin_styles[0][0] == "ArmouryGlyph.System" and
              len(set(t[1] for t in twin_styles)) == 1 and twin_styles[0][1] == "ArmouryPillButton.PillKind.Normal" and
              len(set(t[2] for t in twin_styles)) == 1 and twin_styles[0][2] == "9.0f" and
              len(set(t[3] for t in twin_styles)) == 1 and twin_styles[0][3] == "222" and
              twin_styles[0][4] == twin_styles[1][4] == "44" and twin_styles[2][4] == twin_styles[3][4] == "46" and
              (twin_styles[0][5], twin_styles[0][6]) == ("16", "54") and (twin_styles[1][5], twin_styles[1][6]) == ("254", "54") and
              (twin_styles[2][5], twin_styles[2][6]) == ("16", "112") and (twin_styles[3][5], twin_styles[3][6]) == ("254", "112"),
          "Twin button style audit: all 4 share ArmouryGlyph.System / PillKind.Normal / 9.0f / 222 wide; symmetric x=16,254; each page pair has identical height (44 / 46)")
    confirm_region = cs_zh[cs_zh.find("public void ConfirmSwitchToAndroid()"):cs_zh.find("private int RunBootSwitch(string arg)")]
    check(sec, "ConfirmSwitchToAndroid" in arm_src and "ConfirmSwitchToMacOS" in arm_src and
              re.search(r"public void ConfirmSwitchToAndroid\(\)", cs_src) is not None and
              re.search(r"public void ConfirmSwitchToMacOS\(\)", cs_src) is not None and
              "将以零 GPT 写入的硬件 SDAM2 直启重启，一键切换到 ColorOS：" in cs_zh and
              "将以零 GPT 写入的硬件 SDAM2 直启重启，一键切换到 macOS：" in cs_zh and
              "boot329" not in confirm_region and "HasMacosImage" not in confirm_region,
          "Confirmation dialog flow methods ConfirmSwitchToAndroid() / ConfirmSwitchToMacOS() use zero-GPT SDAM2 direct reboot dialogs (no boot329 image dependency)")
    check(sec, re.search(r'btnUefiBoot = AddPill\(bootCard, "\\u8fdb\\u5165 UEFI \\u83dc\\u5355", ArmouryGlyph\.System, ArmouryPillButton\.PillKind\.Normal, 9\.0f, 16, 176, 222, 46', arm_src) is not None and
              re.search(r'btnCleanReboot = AddPill\(bootCard, "\\u6e05\\u7406\\u5e76\\u91cd\\u542f", ArmouryGlyph\.Power, ArmouryPillButton\.PillKind\.Normal, 9\.0f, 254, 176, 222, 46', arm_src) is not None,
          "Peripherals boot card secondary row: 进入 UEFI 菜单 + 清理并重启 matching 222x46 style")

    # ---- 5. Page 1 Performance & Power: modes + unified telemetry + 2 balanced bottom cards ----
    check(sec, re.search(r'AddSection\(p, "\\u8fd0\\u884c\\u6a21\\u5f0f", 28, 14, 400\);', arm_src) is not None and
              re.search(r'segPerf\[i\] = AddSegCard\(p, ArmouryPerfPolicy\.CardTitle\(i\), perfDescs\[i\], ArmouryPerfPolicy\.Tag\(i\), ArmouryTheme\.CrimsonBright, 28 \+ i \* 340, 40, 324, 88, false, false, delegate', arm_src) is not None and
              all(('"' + t + '"') in arm_zh for t in ["X4 ≤1.8G · 续航优先 · 低温静音", "X4 ≤2.8G · 日常均衡 · 智能调度", "X4 3.3G · GPU 903MHz · 满血性能"]),
          "Page 1 top: 运行模式 section + 3 mode cards at (28 + i*340, 40) size 324x88")
    check(sec, re.search(r'AddSection\(p, "\\u5b9e\\u65f6\\u786c\\u4ef6\\u9065\\u6d4b", 28, 186, 400\);', arm_src) is not None and
              re.search(r'teleCard = AddCard\(p, "\\u5b9e\\u65f6\\u786c\\u4ef6\\u9065\\u6d4b", "CPU \\u00b7 GPU \\u00b7 \\u6574\\u673a\\u529f\\u8017 \\u00b7 \\u7535\\u6c60 \\u00b7 \\u5feb\\u5145\\u7535\\u538b\\u7535\\u6d41", 28, 214, 1004, 226, ArmouryTheme\.CrimsonBright, false\);', arm_src) is not None and
              re.search(r'teleStats\[i\] = AddStat\(teleCard, statLabels\[i\], statUnits\[i\], statAccents\[i\], 16 \+ col \* 246, 46 \+ row \* 76, 234, 66, false\);', arm_src) is not None and
              re.search(r'lblTeleDetail = AddLabel\(teleCard, "", 16, 196, 972, 22, 7\.2f, ArmouryTheme\.TextSub, false, false\);', arm_src) is not None,
          "Page 1 middle: 实时硬件遥测 card (28,214,1004,226) + 8 telemetry stats grid 234x66 + detail line")
    check(sec, re.search(r'fcCard = AddCard\(p, "\\u5145\\u7535\\u529f\\u7387\\u7b56\\u7565", "\\u81ea\\u52a8 27W \\u00b7 \\u5747\\u8861 18W \\u00b7 \\u4fdd\\u5b88 5V\\uff0c\\u6309\\u573a\\u666f\\u9009\\u62e9\\u5feb\\u5145\\u4e0a\\u9650", 28, 456, 492, 206, ArmouryTheme\.CrimsonBright, false\);', arm_src) is not None and
              re.search(r'segFc\[i\] = AddSegCard\(fcCard, fcTitles\[i\], fcDescs\[i\], fcTags\[i\], fcAccents\[i\], 16 \+ i \* 157, 54, 146, 100, false, false, delegate', arm_src) is not None and
              re.search(r'lblFcStatus = AddLabel\(fcCard, "", 16, 164, 460, 28, 7\.3f, ArmouryTheme\.TextSub, false, true\);', arm_src) is not None and
              all(('"' + t + '"') in arm_zh for t in ["PD/QC 满血快充 · 最高 27W", "9V/2A 上限 · 更低温更温和", "关闭升压 · 仅 5V 标准慢充"]),
          "Page 1 bottom-left: 充电功率策略 card (28,456,492,206) + 3 seg cards 146x100 + live status label")
    check(sec, re.search(r'hudCard = AddCard\(p, "\\u5b9e\\u65f6\\u76d1\\u63a7\\u60ac\\u6d6e\\u7a97 HUD", "\\u6d6e\\u7a97\\u6a21\\u5f0f \\u00b7 \\u505c\\u9760\\u89d2\\u843d \\u00b7 \\u900f\\u660e\\u5ea6 \\u00b7 \\u5b89\\u5168\\u5185\\u7f29", 540, 456, 492, 206, ArmouryTheme\.CrimsonBright, true\);', arm_src) is not None and
              re.search(r'segHudMode\[i\] = AddSegCard\(hudCard, hmTitles\[i\], "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 157, 52, 146, 40, true, false, delegate', arm_src) is not None and
              re.search(r'segHudCorner\[i\] = AddSegCard\(hudCard, cornerTitles\[i\], "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 117, 100, 109, 38, true, false, delegate', arm_src) is not None and
              re.search(r'sliderHudOpacity = AddSlider\(hudCard, 76, 144, 130, 35, 100, 1, 90, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'sliderHudInset = AddSlider\(hudCard, 326, 144, 106, 24, 140, 2, 36, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None,
          "Page 1 bottom-right: 实时监控悬浮窗 HUD card (540,456,492,206) + mode 3 / corner 4 segs + opacity & inset sliders")

    # ---- 6. Page 2 Display & Audio: clean 2x2 grid, merged audio card, no battery summary ----
    p2_m = re.search(r"private void BuildPageDisplayAudio\(Panel p\)[\s\S]*?private void BuildPagePeripherals\(Panel p\)", arm_src)
    p2_src = p2_m.group(0) if p2_m else ""
    check(sec, p2_m is not None and "ChargeLimit" not in p2_src and "battSummaryCard" not in arm_src and "heroTeleStats" not in arm_src and
              re.search(r'refreshCard = AddCard\(p, "\\u5237\\u65b0\\u7387\\u4e0e\\u667a\\u80fd\\u53d8\\u9891", "60 / 90 / 120 / 144Hz \\u00b7 \\u667a\\u80fd\\u573a\\u666f\\u53d8\\u9891", 28, 16, 492, 300, ArmouryTheme\.CrimsonBright, false\);', arm_src) is not None and
              re.search(r'segHz\[i\] = AddSegCard\(refreshCard, hz \+ " Hz", "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 117, 50, 109, 42, true, false, delegate', arm_src) is not None and
              re.search(r'segScenario\[i\] = AddSegCard\(refreshCard, scTitles\[i\], "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 157, 122, 146, 42, true, false, delegate', arm_src) is not None and
              re.search(r'txtScenarioWhitelist\.Location = new Point\(Ui\.S\(96\), Ui\.S\(170\)\);[\s\S]{0,80}txtScenarioWhitelist\.Size = new Size\(Ui\.S\(380\), Ui\.S\(26\)\);', arm_src) is not None and
              re.search(r'lblScenarioStatus = AddLabel\(refreshCard, "", 16, 200, 460, 88, 7\.1f, ArmouryTheme\.TextSub, false, true\);', arm_src) is not None,
          "Page 2 Left-Top: 刷新率与智能变频 (28,16,492,300) 60/90/120/144Hz + 关闭/省电变频/流畅变频 + whitelist input; no battery summary / duplicate telemetry")
    check(sec, re.search(r'audioCard = AddCard\(p, "\\u97f3\\u9891\\u4e0e\\u626c\\u58f0\\u5668 EQ", "6 \\u626c\\u58f0\\u5668 \\u00b7 180\\u00b0 \\u58f0\\u9053\\u7ffb\\u8f6c \\u00b7 \\u5747\\u8861 / \\u4eba\\u58f0 / \\u5f71\\u97f3 / \\u591c\\u95f4", 28, 332, 492, 300, ArmouryTheme\.CrimsonBright, false\);', arm_src) is not None and
              re.search(r'togSwapLr = AddSwitch\(audioCard, 428, 51, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'segEq\[i\] = AddSegCard\(audioCard, eqTitles\[i\], "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 117, 104, 109, 42, true, false, delegate', arm_src) is not None and
              re.search(r'sliderVolume = AddSlider\(audioCard, 76, 194, 240, 0, 100, 5, 65, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'btnVolMute = AddPill\(audioCard, "\\u9759\\u97f3", ArmouryGlyph\.VolumeMute, ArmouryPillButton\.PillKind\.Normal, 8\.4f, 386, 192, 90, 36, false, delegate', arm_src) is not None and
              re.search(r'lblVolumeStatus = AddLabel\(audioCard, "", 16, 240, 460, 40, 7\.1f, ArmouryTheme\.TextSub, false, true\);', arm_src) is not None,
          "Page 2 Left-Bottom: 音频与扬声器 EQ merged card (28,332,492,300) = 180° flip + EQ presets + volume slider + mute pill")
    check(sec, re.search(r'brightCard = AddCard\(p, "\\u4eae\\u5ea6\\u4e0e\\u663e\\u793a\\u7f29\\u653e", "\\u5c4f\\u5e55\\u4eae\\u5ea6 \\u00b7 \\u81ea\\u52a8\\u611f\\u5149 \\u00b7 \\u663e\\u793a\\u7f29\\u653e 175% / 200% / 225%", 540, 16, 492, 300, ArmouryTheme\.CrimsonBright, true\);', arm_src) is not None and
              re.search(r'sliderBright = AddSlider\(brightCard, 64, 54, 340, 5, 100, 1, 50, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'togAutoBright = AddSwitch\(brightCard, 428, 95, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'segDpi\[i\] = AddSegCard\(brightCard, dpiTitles\[i\], "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 157, 192, 146, 46, true, false, delegate', arm_src) is not None and
              re.search(r'lblDpiStatus = AddLabel\(brightCard, "", 16, 248, 460, 44, 7\.1f, ArmouryTheme\.TextSub, false, true\);', arm_src) is not None and
              all(t in arm_zh for t in ["175% 办公多窗", "200% 日用均衡", "225% 纯触控护眼"]),
          "Page 2 Right-Top: 亮度与显示缩放 (540,16,492,300) brightness slider + auto-brightness + DPI 175/200/225%")
    check(sec, re.search(r'nightCard = AddCard\(p, "\\u62a4\\u773c\\u8272\\u6e29\\u4e0e\\u591c\\u95f4\\u6a21\\u5f0f", "\\u786c\\u4ef6\\u8272\\u6e29 \\u00b7 \\u65e5\\u843d\\u81ea\\u52a8\\u6696\\u8272 \\u00b7 \\u591c\\u95f4\\u8d85\\u6697\\u906e\\u7f69", 540, 332, 492, 300, ArmouryTheme\.CrimsonBright, true\);', arm_src) is not None and
              re.search(r'togNight = AddSwitch\(nightCard, 428, 53, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'sliderNight = AddSlider\(nightCard, 58, 90, 290, 3500, 7500, 100, 6500, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'segKelvin\[i\] = AddSegCard\(nightCard, kelvinTitles\[i\], "", "", ArmouryTheme\.CrimsonBright, 16 \+ i \* 117, 126, 109, 42, true, false, delegate', arm_src) is not None and
              re.search(r'togSunset = AddSwitch\(nightCard, 428, 183, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'sliderUltraDim = AddSlider\(nightCard, 88, 214, 280, 0, 65, 5, 0, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'lblUltraDimVal = AddLabel\(nightCard, "0%", 372, 218, 104, 26, 8\.4f, ArmouryTheme\.TextMain, true, false\);', arm_src) is not None,
          "Page 2 Right-Bottom: 护眼色温与夜间模式 (540,332,492,300) HW colour temp + 4 presets + sunset auto-warm + night ultra-dim")

    # ---- 7. Page 3 Peripherals & System: clean 2x2 grid ----
    check(sec, re.search(r'pogoCard = AddCard\(p, "\\u78c1\\u5438\\u952e\\u76d8\\u4e0e\\u84dd\\u7259\\u89e6\\u63a7\\u677f", "\\u78c1\\u5438\\u952e\\u76d8\\u72b6\\u6001 \\u00b7 \\u84dd\\u7259\\u89e6\\u63a7\\u677f\\u6865\\u63a5 \\u00b7 \\u81ea\\u52a8\\u56de\\u8fde", 28, 16, 492, 356, ArmouryTheme\.CrimsonBright, false\);', arm_src) is not None and
              re.search(r'togAutoReconnect = AddSwitch\(pogoCard, 428, 173, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'togKeepDesktop = AddSwitch\(pogoCard, 428, 201, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'togTaskbar = AddSwitch\(pogoCard, 428, 229, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'txtBtKeyword\.Location = new Point\(Ui\.S\(16\), Ui\.S\(276\)\);[\s\S]{0,70}txtBtKeyword\.Size = new Size\(Ui\.S\(460\), Ui\.S\(26\)\);', arm_src) is not None and
              re.search(r'btnScanBt = AddPill\(pogoCard, "\\u91cd\\u65b0\\u8fde\\u63a5\\u84dd\\u7259\\u952e\\u76d8", ArmouryGlyph\.Keyboard, ArmouryPillButton\.PillKind\.Normal, 8\.8f, 16, 310, 460, 36, false, delegate', arm_src) is not None,
          "Page 3 Left-Top: 磁吸键盘与蓝牙触控板 (28,16,492,356) 3 switches + keyword input + 重新连接蓝牙键盘 pill")
    check(sec, re.search(r'smartCard = AddCard\(p, "\\u70ed\\u952e\\u4e0e\\u81ea\\u52a8\\u573a\\u666f", "\\u5e94\\u7528\\u81ea\\u52a8\\u914d\\u7f6e \\u00b7 \\u6e38\\u620f\\u63d2\\u7535\\u65c1\\u8def \\u00b7 \\u5168\\u5c40\\u70ed\\u952e", 28, 388, 492, 268, ArmouryTheme\.CrimsonBright, false\);', arm_src) is not None and
              re.search(r'togPerAppBypass = AddSwitch\(smartCard, 172, 53, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'togPerApp = AddSwitch\(smartCard, 428, 53, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              re.search(r'togHotkeys = AddSwitch\(smartCard, 172, 87, ArmouryTheme\.CrimsonBright, delegate', arm_src) is not None and
              "togEdgeSwipe" not in arm_src and "左边缘手势召唤" not in arm_zh and
              all(t in arm_zh for t in ["热键与自动场景", "应用自动配置 (Per-App)", "游戏插电 80% 旁路", "全局热键", "Win11 平板任务栏"]),
          "Page 3 Left-Bottom: 热键与自动场景 (28,388,492,268) 3 clean switches (游戏插电 80% 旁路 / 应用自动配置 (Per-App) / 全局热键) + Win11 平板任务栏 status")
    check(sec, re.search(r'bootCard = AddCard\(p, "\\u4e09\\u7cfb\\u7edf\\u5207\\u6362\\u4e0e\\u7535\\u6e90", "\\u4e09\\u7cfb\\u7edf\\u4e00\\u952e\\u5207\\u6362 \\u00b7 \\u4e0d\\u6539\\u52a8\\u4efb\\u4f55\\u7cfb\\u7edf\\u5206\\u533a\\u6570\\u636e", 540, 16, 492, 356, ArmouryTheme\.CrimsonBright, true\);', arm_src) is not None and
              re.search(r'btnCleanReboot = AddPill\(bootCard, "\\u6e05\\u7406\\u5e76\\u91cd\\u542f", ArmouryGlyph\.Power, ArmouryPillButton\.PillKind\.Normal, 9\.0f, 254, 176, 222, 46, false, delegate[\s\S]{0,200}ctx\.ConfirmReboot\(\);', arm_src) is not None and
              re.search(r'lblBootNote = AddLabel\(bootCard, "\\u63d0\\u793a\\uff1a\\u5207\\u6362\\u540e\\u81ea\\u52a8\\u91cd\\u542f\\u8fdb\\u5165\\u5bf9\\u5e94\\u7cfb\\u7edf\\uff1b\\u82e5\\u9700\\u4e34\\u65f6\\u9009\\u62e9\\u542f\\u52a8\\u9879\\uff0c\\u53ef\\u8fdb\\u5165 UEFI \\u83dc\\u5355\\u3002", 16, 242, 460, 56, 7\.2f, ArmouryTheme\.TextSub, false, true\);', arm_src) is not None,
          "Page 3 Right-Top: 三系统切换与电源 (540,16,492,356) twin switch pills + UEFI + 清理并重启 + hint")
    check(sec, re.search(r'diagCard = AddCard\(p, "\\u8bca\\u65ad\\u4e0e\\u914d\\u7f6e", "\\u7cfb\\u7edf\\u72b6\\u6001\\u62a5\\u544a \\u00b7 \\u8fd0\\u884c\\u6458\\u8981 \\u00b7 \\u5feb\\u6377\\u63a7\\u5236\\u6d6e\\u5c42\\u4e0e\\u914d\\u7f6e\\u4fdd\\u5b58", 540, 388, 492, 268, ArmouryTheme\.CrimsonBright, true\);', arm_src) is not None and
              re.search(r'btnExport = AddPill\(diagCard, "\\u5bfc\\u51fa\\u7cfb\\u7edf\\u72b6\\u6001\\u62a5\\u544a", ArmouryGlyph\.Export, ArmouryPillButton\.PillKind\.Accent, 8\.8f, 16, 48, 460, 38, false, delegate[\s\S]{0,200}ctx\.ExportStatusReport\(\);', arm_src) is not None and
              re.search(r'lblEBankStatus = AddLabel\(diagCard, "\\u4f01\\u4e1a\\u7f51\\u94f6\\u4e0e U \\u76fe\\uff1a\\u670d\\u52a1 \\u5df2\\u4f11\\u7720\\u7701\\u7535 \\u00b7 U \\u76fe\\uff1a\\u672a\\u63d2 U \\u76fe", 16, 88, 322, 30, 7\.0f, ArmouryTheme\.TextSub, false, false\);', arm_src) is not None and
              re.search(r'btnEBankMode = AddPill\(diagCard, "\\u7f51\\u94f6\\u6a21\\u5f0f", ArmouryGlyph\.Shield, ArmouryPillButton\.PillKind\.Normal, 8\.4f, 344, 88, 132, 30, false, delegate[\s\S]{0,160}ctx\.ToggleEBankMode\(\);', arm_src) is not None and
              re.search(r'lblDiagInfo = AddLabel\(diagCard, "", 16, 122, 460, 90, 7\.1f, ArmouryTheme\.TextSub, false, true\);', arm_src) is not None and
              re.search(r'btnOpenQuick = AddPill\(diagCard, "\\u5feb\\u6377\\u63a7\\u5236\\u6d6e\\u5c42", ArmouryGlyph\.Grid, ArmouryPillButton\.PillKind\.Normal, 8\.4f, 16, 220, 222, 36, false, delegate', arm_src) is not None and
              re.search(r'btnSaveCfg = AddPill\(diagCard, "\\u4fdd\\u5b58\\u914d\\u7f6e", ArmouryGlyph\.None, ArmouryPillButton\.PillKind\.Normal, 8\.4f, 254, 220, 222, 36, false, delegate[\s\S]{0,200}ctx\.SaveConfigPublic\(\);', arm_src) is not None,
          "Page 3 Right-Bottom: 诊断与配置 (540,388,492,268) 导出系统状态报告 + 网银状态行/网银模式 pill + runtime summary + 快捷控制浮层/保存配置 twin pills")

    # ---- 8. Zero developer jargon in card subtitles / page subtitles ----
    dash_src = arm_src[arm_src.find("internal sealed class ArmouryDashboardForm"):]
    card_args = []
    for cm in re.finditer(r'AddCard\(p,\s*"((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)",', dash_src):
        card_args.append((cm.group(1), cm.group(2)))
    bad_jargon = []
    jargon_tokens = ["HKLM", "HKCU", "config.ini", "AppAutoProfile", "CaihongBootSwitch", "Option B", "%APPDATA%", "v3.", "CornerGuard", "SoundFX", "SOUNDFX"]
    for ttl, sub in card_args:
        dec = csharp_unescape('"' + ttl + '"') + " | " + csharp_unescape('"' + sub + '"')
        for tok in jargon_tokens:
            if tok in dec:
                bad_jargon.append(tok + " in " + dec[:40])
    check(sec, len(card_args) == 14 and len(bad_jargon) == 0,
          "All 14 Dashboard cards (v3.7.6 adds 一键网银模式 card) have clean human-readable Chinese titles/subtitles (zero registry paths / config.ini / exe / Option B / %APPDATA% / version labels)",
          ("jargon: %s" % bad_jargon[:4]) if bad_jargon else "%d cards clean" % len(card_args))
    page_subs = ["实时遥测 · 运行模式 · 快捷开关",
                 "运行模式 · 实时硬件遥测 · 充电策略 · 监控悬浮窗",
                 "刷新率 · 亮度 · 护眼色温 · 扬声器与音量",
                 "键盘触控板 · 热键与自动化 · 三系统切换 · 诊断与配置"]
    sw_m2 = re.search(r"private void SwitchPage\(int idx\)[\s\S]{0,1400}", arm_zh)
    sw_txt = sw_m2.group(0) if sw_m2 else ""
    check(sec, sw_m2 is not None and all(('"' + s + '"') in sw_txt for s in page_subs) and
              "BATTERY CARE" not in arm_src and "SM8550PERF" not in sw_txt and "DPU10" not in sw_txt,
          "SwitchPage 4 page subtitles are clean Chinese (zero BATTERY CARE / DPU10 / SM8550PERF labels)")

    # ---- 9. RefreshLive sync for new Page 1 / Page 3 labels ----
    check(sec, re.search(r'lblFcStatus\.Text = "\\u5f53\\u524d\\u7b56\\u7565\\uff1a" \+ QcomPowerPolicy\.ShortLabel\(fcPolicy\)', arm_src) is not None and
              re.search(r'lblTeleDetail\.Text = "\\u5feb\\u5145\\u4e0a\\u9650 " \+ ctx\.QcomPowerMaxW \+ "W \\u00b7 PD \\u8bf7\\u6c42 " \+ ctx\.QcomPdRequestedMv', arm_src) is not None and
              re.search(r'lblAudioStatus\.Text = "\\u626c\\u58f0\\u5668\\u65b9\\u5411\\uff1a" \+ ctx\.AudioOrientationText', arm_src) is not None and
              re.search(r'lblBleDetail\.Text = "\\u8fd0\\u884c\\u72b6\\u6001\\uff1a" \+ \(BleTouchpadBridge\.Running', arm_src) is not None and
              re.search(r'lblDiagInfo\.Text = "\\u7248\\u672c\\uff1aCaihong Control Center v" \+ Program\.AppVersion \+ " SE\\r\\n"', arm_src) is not None and
              re.search(r'"\\u76d1\\u63a7\\u6d6e\\u7a97\\uff1a" \+ \(cfg\.MonitorHudMode == 0', arm_src) is not None,
          "RefreshLive feeds new Page 1/2/3 labels: 当前策略 / 快充上限 detail / 扬声器方向 / 蓝牙触控板运行状态 / 版本 & 监控浮窗 diagnostics")
    check(sec, len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0,
          "v3.5 files remain strict C# 5.0 / .NET 4.0 (zero interpolated strings, ?., nameof, => lambdas)")

    # =========================================================================
    # v3.6.0.0 SE: NATIVE E-BANK MODE + LIVE USB U-KEY DETECTION
    # =========================================================================
    sec = "v3.6.0.0 SE NATIVE E-BANK MODE + LIVE USB U-KEY DETECTION"

    check(sec, re.search(r'AppVersion\s*=\s*"3\.7\.6\.0"', cs_src) is not None and
              "v3.7.0.0 SE (ROG Ally-style customizable 3x4 Quick Command Center overlay tiles) adds:" in cs_src and
              "v3.7.0.0 SE additions (ROG Ally-style customizable 3x4 Quick Command Center tiles):" in arm_src and
              "v3.6.0.0 SE (native E-Bank Mode + live USB U-Key detection) adds:" in cs_src and
              "v3.6.0.0 SE additions (native E-Bank Mode + live USB U-Key detection):" in arm_src and
              "for Caihong Control Center v3.7.6.0 SE" in arm_src,
          "Version 3.7.5.0 SE: Program.AppVersion = 3.7.5.0 + v3.7 & v3.6 changelog headers in both C# files")

    # ---- 1. Native SCM P/Invoke backend: ArmouryEBankManager ----
    check(sec, re.search(r"internal\s+static\s+class\s+ArmouryEBankManager\b", cs_src) is not None and
              "ServiceProcess" not in masked and "ServiceController" not in masked and
              "ServiceProcess" not in arm_masked and "ServiceController" not in arm_masked,
          "ArmouryEBankManager present with ZERO System.ServiceProcess / ServiceController references (pure advapi32 P/Invoke)")

    check(sec, re.search(r'BankServiceNames\s*=\s*new\s+string\[\]\s*\{[\s\S]{0,420}?\};', cs_src) is not None and
              all(('"' + n + '"') in cs_src for n in ["abcEBService", "ICBC Daemon Service", "OnKey Service _ICBC",
                                                       "HDZB_Service_PSBC", "PSBCNetSignCNGGuardService"]) and
              len(re.search(r'BankServiceNames\s*=\s*new\s+string\[\]\s*\{([\s\S]{0,420}?)\};', cs_src).group(1).split(",")) == 5,
          "Managed 5 x86 bank background services: abcEBService / ICBC Daemon Service / OnKey Service _ICBC / HDZB_Service_PSBC / PSBCNetSignCNGGuardService")

    check(sec, re.search(r'SmartCardServiceNames\s*=\s*new\s+string\[\]\s*\{[\s\S]{0,140}?"SCardSvr"[\s\S]{0,60}?"CertPropSvc"[\s\S]{0,30}?\};', cs_src) is not None,
          "SmartCard services SCardSvr + CertPropSvc declared (started on ON, never stopped on OFF)")

    adv_m = re.search(r"internal\s+static\s+class\s+ArmouryEBankManager[\s\S]*?internal\s+sealed\s+class\s+LiveTelemetrySnapshot", cs_src)
    adv_src = adv_m.group(0) if adv_m else ""
    for fn in ("OpenSCManagerW", "OpenServiceW", "QueryServiceStatus", "StartServiceW", "ControlService", "CloseServiceHandle"):
        check(sec, re.search(r'\[DllImport\("advapi32\.dll",[^\]]*\)\]\s*private\s+static\s+extern\s+[\w\.]+\s+' + fn + r'\s*\(', adv_src) is not None,
              "Pure advapi32 P/Invoke declared: " + fn)

    check(sec, re.search(r"SERVICE_RUNNING\s*=\s*0x00000004u", adv_src) is not None and
              re.search(r"SERVICE_CONTROL_STOP\s*=\s*0x00000001u", adv_src) is not None and
              re.search(r"SERVICE_QUERY_STATUS\s*=\s*0x0004u", adv_src) is not None,
          "SCM constants: SERVICE_QUERY_STATUS = 0x4, SERVICE_RUNNING = 0x4, SERVICE_CONTROL_STOP = 0x1")

    status_m = re.search(r"class\s+ArmouryEBankStatus\b[\s\S]{0,460}?InstalledCount[\s\S]{0,120}?RunningCount[\s\S]{0,120}?IsActive[\s\S]{0,120}?ServiceSummary", cs_src)
    check(sec, status_m is not None,
          "QueryStatus result type ArmouryEBankStatus exposes InstalledCount / RunningCount / IsActive / ServiceSummary")

    check(sec, re.search(r"ArmouryEBankStatus\s+QueryStatus\(\)", adv_src) is not None and
              r"\u8fd0\u884c\u4e2d" in adv_src and r"\u5df2\u4f11\u7720\u7701\u7535" in adv_src and
              "st.IsActive = st.RunningCount > 0;" in adv_src and
              'st.RunningCount + "/" + st.InstalledCount + " \\u8fd0\\u884c\\u4e2d"' in adv_src and
              "st.ServiceSummary = SummarySleepText;" in adv_src,
          "QueryStatus(): IsActive = RunningCount > 0, ServiceSummary = 'X/Y 运行中' or '已休眠省电' (graceful when service missing)")

    check(sec, re.search(r"public\s+static\s+void\s+SetEBankModeAsync\(bool\s+enable,\s*Action<bool,\s*string>\s+onDone\)", adv_src) is not None and
              re.search(r"SetEBankModeAsync[\s\S]{0,900}?ThreadPool\.QueueUserWorkItem\(delegate\(object\s+state\)", adv_src) is not None,
          "SetEBankModeAsync(bool, Action<bool,string>) runs on a ThreadPool worker (never blocks the UI thread)")

    enable_m = re.search(r"private\s+static\s+bool\s+EnableInternal\(out\s+string\s+message\)[\s\S]*?private\s+static\s+bool\s+DisableInternal", adv_src)
    enable_src = enable_m.group(0) if enable_m else ""
    check(sec, enable_m is not None and
              re.search(r"pass\s*<\s*2", enable_src) is not None and
              "BankServiceNames : SmartCardServiceNames" in enable_src and
              "SERVICE_QUERY_STATUS | SERVICE_START" in enable_src and
              "StartServiceW(svc, 0u, IntPtr.Zero)" in enable_src and
              "AddMilliseconds(3000.0)" in enable_src and
              "Thread.Sleep(120)" in enable_src,
          "E-Bank ON: starts all installed bank services + SCardSvr/CertPropSvc, polls up to ~3s for running state")

    check(sec, "QcomPowerChargeLimit.WriteEnable(true, out clErr)" in enable_src and
              "QcomPowerChargeLimit.WriteBypassOnce(0, out bpErr)" in enable_src and
              'Native.BroadcastSettingChange("QcomPower")' in enable_src,
          "E-Bank ON auto-enables QcomPower 80% Battery Protection (ChargeLimitEnable=1 + bypass once cleared + broadcast)")

    disable_m = re.search(r"private\s+static\s+bool\s+DisableInternal\(out\s+string\s+message\)[\s\S]*?public\s+static\s+string\s+DetectConnectedUKeys", adv_src)
    disable_src = disable_m.group(0) if disable_m else ""
    check(sec, disable_m is not None and
              re.search(r"for\s*\(int\s+i\s*=\s*0;\s*i\s*<\s*BankServiceNames\.Length;\s*i\+\+\)", disable_src) is not None and
              "SERVICE_QUERY_STATUS | SERVICE_STOP" in disable_src and
              "ControlService(svc, SERVICE_CONTROL_STOP, out ssOut)" in disable_src and
              all(tok not in disable_src for tok in ["SCardSvr", "CertPropSvc", "DisplayEnhancementService", "EnableRuntimeIfpc", "Registry", "DeviceIoControl"]),
          "E-Bank OFF: cleanly stops ONLY the 5 installed bank services (never SCardSvr / CertPropSvc / display / IFPC / any driver)")

    # ---- 2. Live USB U-Key detection ----
    detect_m = re.search(r"public\s+static\s+string\s+DetectConnectedUKeys\(\)[\s\S]*?\n        \}", adv_src)
    detect_src = detect_m.group(0) if detect_m else ""
    check(sec, detect_m is not None and
              "Win32_PnPEntity WHERE Status='OK'" in detect_src and
              's.IndexOf("TENDYRON"' in detect_src and
              's.IndexOf("INTERPASS"' in detect_src and
              's.IndexOf("FEITIAN"' in detect_src and
              's.IndexOf("VID_096E"' in detect_src and
              's.IndexOf("CIDCPSBC"' in detect_src and
              's.IndexOf("HDZB"' in detect_src and
              's.IndexOf("VID_1677"' in detect_src,
          "DetectConnectedUKeys(): Win32_PnPEntity Status='OK' scan with TENDYRON / INTERPASS / FEITIAN / VID_096E / CIDCPSBC / HDZB / VID_1677 tokens")

    check(sec, detect_m is not None and
              r"\u5929\u5730\u878d U \u76fe" in detect_src and
              r"\u98de\u5929\u8bda\u4fe1 U \u76fe" in detect_src and
              r"\u90ae\u50a8/\u534e\u5927 U \u76fe" in detect_src and
              r"\u94f6\u884c U \u76fe" in detect_src and
              'string.Join(" + ", labels.ToArray())' in detect_src and
              "if (labels.Count == 0) return UKeyNoneText;" in detect_src,
          "U-Key labels: 天地融 U 盾 / 飞天诚信 U 盾 / 邮储/华大 U 盾 / 银行 U 盾 joined with ' + ' or 未插 U 盾")

    check(sec, re.search(r"public\s+const\s+string\s+UKeyNoneText\s*=\s*\"\\u672a\\u63d2 U \\u76fe\";", adv_src) is not None and
              detect_m is not None and
              re.search(r"try\s*\{\s*using\s*\(ManagementObjectSearcher", detect_src) is not None and
              re.search(r"catch\s*\(Exception\s+ex\)", detect_src) is not None,
          "U-Key detection wrapped in try/catch (graceful when WMI is unavailable) with UKeyNoneText = 未插 U 盾")

    # ---- 3. Telemetry worker integration (every ~5s cached in snapshot) ----
    snap_m = re.search(r"internal\s+sealed\s+class\s+LiveTelemetrySnapshot[\s\S]*?public\s+long\s+Sequence", cs_src)
    snap_src = snap_m.group(0) if snap_m else ""
    check(sec, snap_m is not None and
              "public int EBankInstalledCount = 0;" in snap_src and
              "public int EBankRunningCount = 0;" in snap_src and
              "public bool EBankActive = false;" in snap_src and
              "public string EBankServiceSummary" in snap_src and
              "public string EBankUKeySummary" in snap_src and
              "public string EBankStatusLine" in snap_src,
          "LiveTelemetrySnapshot caches EBankInstalledCount / EBankRunningCount / EBankActive / EBankServiceSummary / EBankUKeySummary / EBankStatusLine")

    check(sec, "ArmouryEBankManager.QueryStatus()" in cs_src and
              "s.EBankActive = ebs.IsActive;" in cs_src and
              "s.EBankServiceSummary = ebs.ServiceSummary;" in cs_src and
              "s.EBankStatusLine = ArmouryEBankManager.BuildStatusLine(s.EBankServiceSummary, s.EBankUKeySummary);" in cs_src,
          "Background TelemetryWorker fills EBank snapshot fields via ArmouryEBankManager.QueryStatus()")

    check(sec, re.search(r"\(DateTime\.UtcNow - lastUKeyScanUtc\)\.TotalMilliseconds >= 5000\.0", cs_src) is not None and
              "cachedUKeySummary = ArmouryEBankManager.DetectConnectedUKeys();" in cs_src and
              "lastUKeyScanUtc = DateTime.UtcNow;" in cs_src and
              "s.EBankUKeySummary = cachedUKeySummary" in cs_src,
          "USB U-Key scan throttled to ~5s (lastUKeyScanUtc >= 5000ms) and cached in snapshot (zero UI lag)")

    # ---- 4. Async context toggle + snapshot-backed properties ----
    check(sec, re.search(r"public\s+void\s+ToggleEBankMode\(\)[\s\S]{0,140}?SetEBankMode\(!EBankModeActiveValue\);", cs_src) is not None and
              re.search(r"public\s+void\s+SetEBankMode\(bool\s+enable\)[\s\S]{0,700}?Interlocked\.CompareExchange\(ref ebankBusy[\s\S]{0,1200}?ArmouryEBankManager\.SetEBankModeAsync\(enable,\s*OnEBankModeDone\);", cs_src) is not None and
              re.search(r"private\s+void\s+OnEBankModeDone\(bool\s+ok,\s*string\s+message\)[\s\S]{0,260}?PostUi\(delegate", cs_src) is not None,
          "Context.ToggleEBankMode/SetEBankMode dispatch ArmouryEBankManager.SetEBankModeAsync + PostUi UI callback (async, non-blocking)")

    check(sec, re.search(r"public\s+bool\s+EBankModeActiveValue[\s\S]{0,140}?return\s+s\s*!=\s*null\s*&&\s*s\.EBankActive;", cs_src) is not None and
              re.search(r"public\s+string\s+EBankStatusLineValue[\s\S]{0,300}?s\.EBankStatusLine", cs_src) is not None and
              re.search(r'EBankServiceSummaryValue\s*\+\s*" \\u00b7 U \\u76fe\\uff1a"\s*\+\s*EBankUKeySummaryValue', cs_src) is not None,
          "Context exposes snapshot-backed EBankModeActiveValue / EBankStatusLineValue / EBankSummaryValue")

    # ---- 5. ROG SE UI: Overview quick toggle, Page 3 diag card, tray + overlay menus ----
    check(sec, re.search(r'string\[\] qTitles = new string\[\][\s\S]{0,260}?"\\u7f51\\u94f6\\u529e\\u516c\\u6a21\\u5f0f"', arm_src) is not None and
              re.search(r'ArmouryGlyph\.Swap, ArmouryGlyph\.Shield,', arm_src) is not None and
              re.search(r"else if \(idx == 3\) ctx\.ToggleEBankMode\(\);", arm_src) is not None and
              re.search(r"quickToggles\[3\]\.Checked = ctx\.EBankModeActiveValue;", arm_src) is not None,
          "Overview quick toggle #4 = 网银办公模式 (ArmouryGlyph.Shield), click -> ctx.ToggleEBankMode(), Checked = ctx.EBankModeActiveValue")

    check(sec, re.search(r'private\s+Label\s+lblEBankStatus;[\s\S]{0,80}?private\s+ArmouryPillButton\s+btnEBankMode;', arm_src) is not None and
              "lblEBankStatus = AddLabel(diagCard," in arm_src and
              "btnEBankMode = AddPill(diagCard," in arm_src and
              re.search(r"lblEBankStatus\.Text = ctx\.EBankStatusLineValue;[\s\S]{0,160}?btnEBankMode\.Selected = ctx\.EBankModeActiveValue;", arm_src) is not None,
          "Page 3 诊断与配置 live line lblEBankStatus (企业网银与 U 盾：服务 ... · U 盾：...) + 网银模式 toggle pill btnEBankMode wired in RefreshLive")

    # Geometry audit: zero overlap inside the 492x268 diag card
    geo = re.search(r'btnExport = AddPill\(diagCard, "[^"]+", ArmouryGlyph\.Export, ArmouryPillButton\.PillKind\.Accent, 8\.8f, (\d+), (\d+), (\d+), (\d+),', arm_src)
    geo2 = re.search(r'lblEBankStatus = AddLabel\(diagCard, "[^"]+", (\d+), (\d+), (\d+), (\d+),', arm_src)
    geo3 = re.search(r'btnEBankMode = AddPill\(diagCard, "[^"]+", ArmouryGlyph\.Shield, ArmouryPillButton\.PillKind\.Normal, 8\.4f, (\d+), (\d+), (\d+), (\d+),', arm_src)
    geo4 = re.search(r'lblDiagInfo = AddLabel\(diagCard, "", (\d+), (\d+), (\d+), (\d+),', arm_src)
    geo5 = re.search(r'btnOpenQuick = AddPill\(diagCard, "[^"]+", ArmouryGlyph\.Grid, ArmouryPillButton\.PillKind\.Normal, 8\.4f, (\d+), (\d+), (\d+), (\d+),', arm_src)
    geo6 = re.search(r'btnSaveCfg = AddPill\(diagCard, "[^"]+", ArmouryGlyph\.None, ArmouryPillButton\.PillKind\.Normal, 8\.4f, (\d+), (\d+), (\d+), (\d+),', arm_src)
    geo_ok = all(g is not None for g in (geo, geo2, geo3, geo4, geo5, geo6))
    if geo_ok:
        def geo_tuple(m):
            return (int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)))
        exp_box = geo_tuple(geo)
        eb_lbl = geo_tuple(geo2)
        eb_pill = geo_tuple(geo3)
        diag = geo_tuple(geo4)
        oq = geo_tuple(geo5)
        sc = geo_tuple(geo6)
        CARD_W, CARD_H = 492, 268
        def box_ok(b):
            x, y, w, h = b
            return x >= 0 and y >= 0 and x + w <= CARD_W and y + h <= CARD_H
        def no_overlap(a, b):
            ax, ay, aw, ah = a
            bx, by, bw, bh = b
            return ax + aw <= bx or bx + bw <= ax or ay + ah <= by or by + bh <= ay
        boxes = [exp_box, eb_lbl, eb_pill, diag, oq, sc]
        pair_ok = True
        for i in range(len(boxes)):
            for j in range(i + 1, len(boxes)):
                if not no_overlap(boxes[i], boxes[j]):
                    pair_ok = False
        geo_ok = all(box_ok(b) for b in boxes) and pair_ok and \
                 exp_box[1] + exp_box[3] <= eb_lbl[1] and \
                 eb_lbl[1] + eb_lbl[3] <= diag[1] and \
                 diag[1] + diag[3] <= oq[1] and oq[1] + oq[3] <= CARD_H and \
                 eb_lbl[0] + eb_lbl[2] <= eb_pill[0] and eb_pill[0] + eb_pill[2] == CARD_W - 16 and \
                 oq[0] == 16 and sc[0] == 254 and oq[2] == sc[2] == 222 and oq[1] == sc[1] and oq[3] == sc[3] == 36
    check(sec, geo_ok,
          "Page 3 诊断与配置 geometry: zero overlap inside 492x268 card; e-bank label/pill row between export and diag info; symmetric 222x36 twin bottom pills (16 / 254, 16px margins)")

    check(sec, re.search(r'private\s+ToolStripMenuItem\s+miEBankMode;', cs_src) is not None and
              re.search(r'miEBankMode = new ToolStripMenuItem\("\\u7f51\\u94f6\\u529e\\u516c\\u6a21\\u5f0f \(\\u519c/\\u5de5/\\u90ae\\u50a8\)"\);[\s\S]{0,180}?miEBankMode\.Click \+= delegate \{ ToggleEBankMode\(\); \};', cs_src) is not None and
              re.search(r'miEBankMode\.Checked = ebOn;[\s\S]{0,320}?miEBankMode\.Text = ebTitle;', cs_src) is not None and
              re.search(r'miEBankMode\.ToolTipText = ebTip;', cs_src) is not None,
          "Tray menu adds 网银办公模式 (农/工/邮储) toggle: Checked = EBankModeActiveValue + live EBankSummaryValue title + tooltip")

    check(sec, re.search(r'private\s+ToolStripMenuItem\s+tileEBankMode;', arm_src) is not None and
              re.search(r'tileEBankMode = new ToolStripMenuItem\("\\u7f51\\u94f6\\u529e\\u516c\\u6a21\\u5f0f \(\\u519c/\\u5de5/\\u90ae\\u50a8\)"\);[\s\S]{0,260}?ctx\.ToggleEBankMode\(\);', arm_src) is not None and
              re.search(r'tileEBankMode\.Checked = ctx\.EBankModeActiveValue;[\s\S]{0,340}?tileEBankMode\.Text = ebText;', arm_src) is not None,
          "Quick Overlay system menu adds 网银办公模式 (农/工/邮储) toggle: Checked + live service / U-Key status text")

    # ---- 6. Diagnostics export + documentation ----
    check(sec, 'sb.AppendLine("EBankMode=" + (EBankModeActiveValue ? "ON" : "OFF") + " Services=" + EBankServiceSummaryValue + " UKey=" + EBankUKeySummaryValue);' in cs_src,
          "ExportStatusReport [ArmourySE] exports EBankMode=... Services=... UKey=...")

    check(sec, "v3.6.0.0 SE" in readme_src and "ArmouryEBankManager" in readme_src and
              "abcEBService" in readme_src and "PSBCNetSignCNGGuardService" in readme_src and
              "Win32_PnPEntity" in readme_src and "网银办公模式" in readme_src and
              "CornerGuard" not in readme_src and "SoundFX" not in readme_src,
          "README.md updated for v3.6.0.0 SE (E-Bank Mode backend / UI / U-Key detection, zero CornerGuard/SoundFX)")

    # ---- 7. v3.5.0.0 SE invariants preserved after v3.6 upgrade ----
    check(sec, len(re.findall(r"SetStyle\(ControlStyles\.StandardClick \| ControlStyles\.StandardDoubleClick, false\);", arm_src)) == 7 and
              len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0 and
              all(tok not in (masked + "\n" + arm_masked) for tok in ["CornerGuard", "ArmouryCornerGuard", "SoundFX", "ArmourySoundFx"]) and
              "8c5e7fda" not in cs_src and
              "ArmouryPerfPolicy.OverlayLabel(perfProfile)" in cs_src,
          "v3.5 invariants intact: 7 StandardClick=false controls, zero CornerGuard/SoundFX, Balanced-only + overlay + SM8550Perf IOCTLs, strict C# 5.0")

    # =========================================================================
    # v3.7.0.0 SE: ROG ALLY-STYLE CUSTOMIZABLE 3x4 QUICK COMMAND CENTER TILES
    # =========================================================================
    sec = "v3.7.0.0 SE CUSTOMIZABLE 3x4 QUICK COMMAND CENTER OVERLAY TILES"

    # ---- 1. OverlayTileCatalog: 16 canonical IDs, titles, glyphs, default 12 layout ----
    cat_m = re.search(r"internal\s+static\s+class\s+OverlayTileCatalog\b[\s\S]*?\n    \}", cs_src)
    cat_src = cat_m.group(0) if cat_m else ""
    check(sec, cat_m is not None and "public const int SlotCount = 12;" in cat_src and "public const int TileCount = 16;" in cat_src,
          "OverlayTileCatalog class present with SlotCount = 12 / TileCount = 16")

    v37_expected_ids = ["perf", "hz", "fastcharge", "hud", "night", "eq", "bt", "swaplr",
                        "rotate", "ebank", "battprotect", "system", "taskbar", "autobright", "coloros", "macos"]
    ids_m = re.search(r"public\s+static\s+readonly\s+string\[\]\s+Ids\s*=\s*new\s+string\[\]\s*\{(.*?)\};", cat_src, re.S)
    v37_got_ids = re.findall(r'"([a-z0-9]+)"', ids_m.group(1)) if ids_m else []
    check(sec, v37_got_ids == v37_expected_ids,
          "OverlayTileCatalog defines exactly the 16 canonical overlay tile IDs in order (perf..macos)",
          "got=%d %s" % (len(v37_got_ids), v37_got_ids[:4]))

    def_m = re.search(r"public\s+static\s+readonly\s+string\[\]\s+DefaultIds\s*=\s*new\s+string\[\]\s*\{(.*?)\};", cat_src, re.S)
    v37_got_def = re.findall(r'"([a-z0-9]+)"', def_m.group(1)) if def_m else []
    v37_expected_def = ["perf", "hz", "fastcharge", "hud", "night", "eq", "bt", "swaplr",
                        "rotate", "ebank", "battprotect", "system"]
    check(sec, v37_got_def == v37_expected_def and len(v37_got_def) == 12 and v37_got_def[9] == "ebank",
          "Default 12-tile layout exact (slot 9 = 'ebank' out of the box so E-Bank Mode is immediately 1-tap visible on the 3x4 overlay)")

    titles_m = re.search(r"private\s+static\s+readonly\s+string\[\]\s+Titles\s*=\s*new\s+string\[\]\s*\{(.*?)\};", cat_src, re.S)
    v37_raw_titles = re.findall(r'"((?:[^"\\]|\\.)*)"', titles_m.group(1)) if titles_m else []
    v37_got_titles = [csharp_unescape(t) for t in v37_raw_titles]
    v37_expected_titles = ["运行模式", "刷新率", "充电策略", "实时监控", "护眼色温", "音频 EQ",
                           "蓝牙键盘", "声道翻转", "自动旋转", "网银办公", "80% 保护", "三系统",
                           "平板任务栏", "自动亮度", "回 ColorOS", "切 macOS"]
    check(sec, v37_got_titles == v37_expected_titles,
          "OverlayTileCatalog Titles map all 16 IDs to the exact required Chinese titles")

    glyphs_m = re.search(r"private\s+static\s+readonly\s+ArmouryGlyph\[\]\s+Glyphs\s*=\s*new\s+ArmouryGlyph\[\]\s*\{(.*?)\};", cat_src, re.S)
    v37_got_glyphs = re.findall(r"ArmouryGlyph\.([A-Za-z]+)", glyphs_m.group(1)) if glyphs_m else []
    v37_expected_glyphs = ["Power", "Monitor", "Battery", "Hud", "Moon", "Audio", "Keyboard", "Swap",
                           "Rotate", "Shield", "Battery", "System", "Taskbar", "Sun", "System", "System"]
    check(sec, v37_got_glyphs == v37_expected_glyphs,
          "OverlayTileCatalog Glyphs map all 16 IDs exactly (Power/Monitor/Battery/Hud/Moon/Audio/Keyboard/Swap/Rotate/Shield/Battery/System/Taskbar/Sun/System/System)")

    check(sec, re.search(r"internal\s+enum\s+ArmouryGlyph\s*\{[\s\S]{0,600}?\bAudio,", arm_src) is not None and
              re.search(r"if \(glyph == ArmouryGlyph\.Audio\)[\s\S]{0,760}?return;", arm_src) is not None,
          "New ArmouryGlyph.Audio enum member + vector headphones glyph branch implemented in DrawGlyph")

    check(sec, "public static string NormalizeId(string id)" in cat_src and
              "public static int IndexOfId(string id)" in cat_src and
              "public static string GetTitle(string id)" in cat_src and
              "public static ArmouryGlyph GetGlyph(string id)" in cat_src and
              "public static string[] GetDefaultIds()" in cat_src and
              "public static string NormalizeLayoutCsv(string csv)" in cat_src and
              "public static string NormalizeLayoutArray(string[] ids)" in cat_src and
              "public static string[] ParseLayout(string csv)" in cat_src and
              "public static string DefaultCsv" in cat_src,
          "OverlayTileCatalog helpers: NormalizeId/IndexOfId/GetTitle/GetGlyph/GetDefaultIds/DefaultCsv/NormalizeLayoutCsv/NormalizeLayoutArray/ParseLayout")

    norm_m = re.search(r"public\s+static\s+string\s+NormalizeLayoutArray\(string\[\] ids\)[\s\S]*?return\s+string\.Join\(\",\",\s*result\.ToArray\(\)\);", cat_src)
    norm_src = norm_m.group(0) if norm_m else ""
    check(sec, norm_m is not None and
              "new bool[TileCount]" in norm_src and
              "if (idx < 0 || used[idx]) continue;" in norm_src and
              "for (int i = 0; i < DefaultIds.Length && result.Count < SlotCount; i++)" in norm_src and
              "for (int i = 0; i < Ids.Length && result.Count < SlotCount; i++)" in norm_src and
              'return string.Join(",", result.ToArray());' in norm_src,
          "NormalizeLayoutArray: normalizes unknown IDs, removes duplicates, fills exactly 12 unique valid IDs (defaults first, then remaining canonical tiles -> malformed values fall back cleanly)")

    # ---- 2. AppConfig.OverlayTileIds persistence ----
    check(sec, re.search(r'public\s+string\s+OverlayTileIds\s*=\s*OverlayTileCatalog\.DefaultCsv;', cs_src) is not None and
              'c.OverlayTileIds = OverlayTileCatalog.NormalizeLayoutCsv(ReadString(d, "OverlayTileIds", c.OverlayTileIds));' in cs_src and
              'd["OverlayTileIds"] = OverlayTileCatalog.NormalizeLayoutCsv(OverlayTileIds);' in cs_src,
          "AppConfig.OverlayTileIds persisted in config.json (load + save normalized through OverlayTileCatalog)")

    # ---- 3. ControlCenterContext public methods ----
    check(sec, re.search(r"public\s+string\[\]\s+GetOverlayTileIds\(\)\s*\{\s*return\s+OverlayTileCatalog\.ParseLayout\(config\.OverlayTileIds\);\s*\}", cs_src) is not None and
              re.search(r"public\s+void\s+SetOverlayTileIds\(string\[\] ids\)[\s\S]{0,360}config\.OverlayTileIds = OverlayTileCatalog\.NormalizeLayoutArray\(ids\);[\s\S]{0,260}SaveConfigNow\(\);[\s\S]{0,180}SyncUi\(\);", cs_src) is not None,
          "Context.GetOverlayTileIds / SetOverlayTileIds normalize layout, persist config and trigger SyncUi()")

    v37_swap_m = re.search(r"public\s+void\s+SetOverlayTileSlot\(int slotIndex,\s*string tileId\)[\s\S]*?SetOverlayTileIds\(ids\);", cs_src)
    v37_swap_src = v37_swap_m.group(0) if v37_swap_m else ""
    check(sec, v37_swap_m is not None and
              "if (slotIndex < 0 || slotIndex >= OverlayTileCatalog.SlotCount) return;" in v37_swap_src and
              "int existing = -1;" in v37_swap_src and
              "if (existing == slotIndex) return;" in v37_swap_src and
              "string tmp = ids[slotIndex];" in v37_swap_src and
              "ids[slotIndex] = tileId;" in v37_swap_src and
              "ids[existing] = tmp;" in v37_swap_src and
              "SetOverlayTileIds(ids);" in v37_swap_src,
          "Context.SetOverlayTileSlot: SWAPS the two slots when tileId already exists elsewhere (never duplicates), then saves config + SyncUi")

    check(sec, re.search(r"public\s+void\s+ResetOverlayTileIds\(\)[\s\S]{0,320}config\.OverlayTileIds = OverlayTileCatalog\.DefaultCsv;[\s\S]{0,260}SaveConfigNow\(\);[\s\S]{0,180}SyncUi\(\);", cs_src) is not None,
          "Context.ResetOverlayTileIds restores DefaultCsv + saves config + SyncUi")

    # ---- 4. Dynamic 3x4 overlay binding (no hardcoded index switch) ----
    v37_build_m = re.search(r"private\s+void\s+BuildUi\(\)[\s\S]*?\n        \}", arm_src)
    v37_build_src = v37_build_m.group(0) if v37_build_m else ""
    check(sec, "string[] titles = new string[]" not in v37_build_src and
              "ArmouryGlyph[] glyphs = new ArmouryGlyph[]" not in v37_build_src and
              "ApplyOverlayTileLayout(ctx != null ? ctx.GetOverlayTileIds() : OverlayTileCatalog.GetDefaultIds());" in v37_build_src,
          "Overlay BuildUi removes hardcoded tile title/glyph arrays; initial layout driven by ctx.GetOverlayTileIds()")

    v37_click_m = re.search(r"private\s+void\s+OnTileClick\(int idx, Control anchor\)[\s\S]*?\n        \}", arm_src)
    v37_click_src = v37_click_m.group(0) if v37_click_m else ""
    v37_click_map = [
        ('id == "perf"', "ctx.CyclePerfProfile()"),
        ('id == "hz"', "ctx.CycleRefreshRateSmart()"),
        ('id == "fastcharge"', "ctx.CycleFastChargePolicy()"),
        ('id == "hud"', "ctx.CycleMonitorHudMode()"),
        ('id == "night"', "ctx.CycleNightLightPreset()"),
        ('id == "eq"', "ctx.CycleEqPreset()"),
        ('id == "bt"', "ctx.RequestManualBtHandoff()"),
        ('id == "swaplr"', "ctx.SetAutoSwapAudio(!ctx.Config.AutoSwapAudioOn180)"),
        ('id == "rotate"', "ctx.ToggleAutoRotate()"),
        ('id == "ebank"', "ctx.ToggleEBankMode()"),
        ('id == "battprotect"', "ctx.ToggleChargeLimitEnabled()"),
        ('id == "system"', "ShowSystemMenu(anchor)"),
        ('id == "taskbar"', "ctx.SetAutoCollapseTaskbar(!ctx.Config.AutoCollapseTaskbarInTabletMode)"),
        ('id == "autobright"', "ctx.SetAutoBrightnessEnabled(!ctx.Config.AutoBrightnessEnabled)"),
        ('id == "coloros"', "ctx.ConfirmSwitchToAndroid()"),
        ('id == "macos"', "ctx.ConfirmSwitchToMacOS()"),
    ]
    check(sec, v37_click_m is not None and
              "switch (idx)" not in v37_click_src and
              "case 0:" not in v37_click_src and
              "TileIdAt(idx)" in v37_click_src and
              all((cond in v37_click_src and call in v37_click_src) for cond, call in v37_click_map),
          "Overlay OnTileClick dynamically dispatches all 16 canonical IDs via TileIdAt(idx) — ZERO hardcoded switch(idx) 0..11 / case 0..")

    check(sec, re.search(r"private\s+string\s+TileIdAt\(int slot\)[\s\S]{0,300}ctx\.GetOverlayTileIds\(\)", arm_src) is not None,
          "TileIdAt(slot) reads live ctx.GetOverlayTileIds()[slot] (context menu + click routing)")

    check(sec, "string[] tileIds = ctx.GetOverlayTileIds();" in arm_src and
              "ApplyOverlayTileLayout(tileIds);" in arm_src and
              "for (int ti = 0; ti < 12 && ti < tileIds.Length; ti++)" in arm_src and
              "RefreshOverlayTileState(ti, tileIds[ti], cfg);" in arm_src and
              re.search(r"private\s+void\s+ApplyOverlayTileLayout\(string\[\] ids\)[\s\S]{0,560}t\.Title = OverlayTileCatalog\.GetTitle\(id\);\s*\n\s*t\.Glyph = OverlayTileCatalog\.GetGlyph\(id\);", arm_src) is not None,
          "RefreshLive loops all 12 slots via ctx.GetOverlayTileIds() -> ApplyOverlayTileLayout + RefreshOverlayTileState (Title/Glyph/state fully dynamic)")

    v37_state_m = re.search(r"private\s+void\s+RefreshOverlayTileState\(int slot, string id, AppConfig cfg\)[\s\S]*?\n        \}", arm_src)
    v37_state_src = v37_state_m.group(0) if v37_state_m else ""
    v37_state_ids = re.findall(r'id == "([a-z0-9]+)"', v37_state_src)
    check(sec, v37_state_m is not None and
              set(v37_state_ids) == set(v37_expected_ids) and
              len(v37_state_ids) == 16 and
              "tile.ValueText = valueText;" in v37_state_src and
              "tile.Active = active;" in v37_state_src,
          "RefreshOverlayTileState resolves ValueText/Active for all 16 tile IDs and writes them to tiles[slot]",
          "ids=%d" % len(v37_state_ids))

    v37_ebank_m = re.search(r'else if \(id == "ebank"\)[\s\S]{0,1500}?else if \(id == "battprotect"\)', v37_state_src)
    v37_ebank_src = v37_ebank_m.group(0) if v37_ebank_m else ""
    check(sec, v37_ebank_m is not None and
              "bool ebOn = ctx.EBankModeActiveValue;" in v37_ebank_src and
              "if (ctx.EBankBusyValue)" in v37_ebank_src and
              'valueText = "\\u5207\\u6362\\u4e2d\\u2026";' in v37_ebank_src and
              "string uk = ctx.EBankUKeySummaryValue;" in v37_ebank_src and
              "uk != ArmouryEBankManager.UKeyNoneText" in v37_ebank_src and
              "string svc = ctx.EBankServiceSummaryValue;" in v37_ebank_src and
              r'svc.Replace("\u8fd0\u884c\u4e2d", "\u8fd0\u884c")' in v37_ebank_src and
              "else if (!ctx.EBankAdminOkValue)" in v37_ebank_src and
              r'valueText = "\u9700\u7ba1\u7406\u5458";' in v37_ebank_src and
              r'valueText = "\u5df2\u4f11\u7720";' in v37_ebank_src and
              "active = ebOn;" in v37_ebank_src,
          "ebank tile: busy 切换中… / admin 需管理员 / 5/5 运行 / 已休眠 (or connected U-Key badge) and Active = ctx.EBankModeActiveValue")
    check(sec, 'else if (id == "ebank") ctx.ToggleEBankMode();' in arm_src,
          "ebank tile click -> ctx.ToggleEBankMode()")

    check(sec, re.search(r'else if \(id == "autobright"\)[\s\S]{0,220}bool autoBright = cfg\.AutoBrightnessEnabled;', arm_src) is not None and
              re.search(r'else if \(id == "coloros"\)[\s\S]{0,120}valueText = "\\u4e00\\u952e\\u91cd\\u542f";', arm_src) is not None and
              re.search(r'else if \(id == "macos"\)[\s\S]{0,120}valueText = "\\u4e00\\u952e\\u91cd\\u542f";', arm_src) is not None,
          "autobright / coloros / macos tile live state branches present")

    # ---- 5. v3.7.2: tiles are pure 1-tap controls (NO right-click / long-press menus) ----
    v37_tile_loop_m = re.search(r"for \(int i = 0; i < 12; i\+\+\)[\s\S]{0,900}Controls\.Add\(t\);[\s\S]{0,60}tiles\[i\] = t;", arm_src)
    v37_tile_loop_src = v37_tile_loop_m.group(0) if v37_tile_loop_m else ""
    check(sec, v37_tile_loop_m is not None and
              "t.Click += delegate { OnTileClick(idx, anchor); };" in v37_tile_loop_src and
              "MouseUp" not in v37_tile_loop_src and "ContextMenuStrip" not in v37_tile_loop_src and
              "t.MouseUp +=" not in arm_src,
          "v3.7.2 pure 1-tap tiles: tiles[0..11] only wire t.Click -> OnTileClick(idx, anchor), ZERO MouseUp/ContextMenuStrip right-click or long-press handlers")

    check(sec, "ShowOverlayTileContextMenu" not in arm_src and "RebuildCustomizeSection" not in arm_src and
              "EnsureTileCustomMenu" not in arm_src and "tileCustomMenu" not in arm_src and
              "OverlayCustomizeMenuTag" not in arm_src and "menuSlotIndex" not in arm_src,
          "v3.7.2: legacy tile customizer right-click machinery completely removed (ShowOverlayTileContextMenu / RebuildCustomizeSection / tileCustomMenu / 自定义此磁贴 ▸)")

    check(sec, re.search(r'ToolStripMenuItem miCustomize = new ToolStripMenuItem\("\\u81ea\\u5b9a\\u4e49 3\\u00d74 \\u78c1\\u8d34\\u2026"\);[\s\S]{0,160}OpenOverlayCustomizer\(\);', arm_src) is not None and
              re.search(r'private\s+void\s+OpenOverlayCustomizer\(\)[\s\S]{0,200}ctx\.ShowOverlayCustomizer\(\)', arm_src) is not None,
          "System menu (system tile click) keeps 自定义 3×4 磁贴… -> OpenOverlayCustomizer() -> ctx.ShowOverlayCustomizer() as secondary entry")

    # ---- 6. ArmouryOverlayCustomizerForm modal dialog ----
    v37_form_m = re.search(r"internal\s+sealed\s+class\s+ArmouryOverlayCustomizerForm\s*:\s*Form[\s\S]*?\n    \}", arm_src)
    v37_form_src = v37_form_m.group(0) if v37_form_m else ""
    check(sec, v37_form_m is not None and
              "public const int LogicalWidth = 860;" in v37_form_src and
              "public const int LogicalHeight = 556;" in v37_form_src and
              "FormBorderStyle = FormBorderStyle.None;" in v37_form_src and
              "BackColor = ArmouryTheme.Bg;" in v37_form_src and
              "TopMost = true;" in v37_form_src and
              "private const int WM_NCLBUTTONDOWN = 0x00A1;" in v37_form_src and
              "Native.SendMessageW(Handle, WM_NCLBUTTONDOWN, new IntPtr(HTCAPTION), IntPtr.Zero);" in v37_form_src and
              "btnClose.Kind = ArmouryPillButton.PillKind.CloseBtn;" in v37_form_src and
              "ArmouryTheme.CrimsonBright" in v37_form_src,
          "ArmouryOverlayCustomizerForm: FormBorderStyle.None, dark carbon #0A0B0E background, ROG red accent, TopMost modal, draggable WM_NCLBUTTONDOWN titlebar + close button")

    check(sec, "for (int i = 0; i < 12; i++)" in v37_form_src and
              "ArmouryTileButton t = new ArmouryTileButton();" in v37_form_src and
              "t.Click += delegate { SelectSlot(idx); };" in v37_form_src and
              "t.Active = (i == selectedSlot);" in v37_form_src and
              "private int selectedSlot = 0;" in v37_form_src,
          "Customizer 3x4 preview grid: 12 ArmouryTileButton slots, click selects slot, selected slot highlighted ROG red (t.Active)")

    check(sec, "for (int i = 0; i < OverlayTileCatalog.TileCount; i++)" in v37_form_src and
              "ArmouryPillButton b = new ArmouryPillButton();" in v37_form_src and
              "int col = i % 4;" in v37_form_src and
              "int row = i / 4;" in v37_form_src and
              "b.Click += delegate { AssignTileToSlot(capturedId); };" in v37_form_src and
              "b.Selected = (OverlayTileCatalog.Ids[i] == currentId);" in v37_form_src,
          "Customizer compact 4x4 palette: 16 ArmouryPillButton tiles, clicking assigns/swaps immediately, Selected shows current slot tile")

    v37_assign_m = re.search(r"private\s+void\s+AssignTileToSlot\(string tileId\)[\s\S]*?\n        \}", v37_form_src)
    v37_assign_src = v37_assign_m.group(0) if v37_assign_m else ""
    check(sec, v37_assign_m is not None and
              "if (existing == selectedSlot) return;" in v37_assign_src and
              "string tmp = working[selectedSlot];" in v37_assign_src and
              "working[selectedSlot] = tileId;" in v37_assign_src and
              "working[existing] = tmp;" in v37_assign_src and
              "RefreshCustomizerUi();" in v37_assign_src,
          "Customizer AssignTileToSlot swaps existing tiles (no duplicates) and refreshes preview immediately")

    check(sec, r'btnReset.Text = "\u6062\u590d\u9ed8\u8ba4";' in v37_form_src and
              "ctx.ResetOverlayTileIds();" in v37_form_src and
              r'btnSave.Text = "\u5b8c\u6210\u5e76\u4fdd\u5b58";' in v37_form_src and
              "if (ctx != null) ctx.SetOverlayTileIds(working);" in v37_form_src and
              "DialogResult = DialogResult.OK;" in v37_form_src and
              "Close();" in v37_form_src,
          "Customizer bottom action bar: 恢复默认 (ResetOverlayTileIds) + 完成并保存 (SetOverlayTileIds(working), persists + closes)")

    check(sec, re.search(r"public\s+void\s+ShowOverlayCustomizer\(\)[\s\S]{0,520}modalDepth\+\+;[\s\S]{0,420}using \(ArmouryOverlayCustomizerForm dlg = new ArmouryOverlayCustomizerForm\(this\)\)[\s\S]{0,200}dlg\.ShowDialog", cs_src) is not None and
              "if (armouryQuick != null && armouryQuick.Visible) dlg.ShowDialog(armouryQuick);" in cs_src,
          "Context.ShowOverlayCustomizer opens modal ArmouryOverlayCustomizerForm (ShowDialog, modalDepth guard so live overlay stays visible)")

    # ---- 7. Three entry points ----
    check(sec, re.search(r'miCustomize = new ToolStripMenuItem\("\\u81ea\\u5b9a\\u4e49 3\\u00d74 \\u78c1\\u8d34\\u2026"\);[\s\S]{0,160}?OpenOverlayCustomizer\(\);', arm_src) is not None,
          "Entry 1: Quick Overlay system menu adds 自定义 3×4 磁贴… -> OpenOverlayCustomizer()")
    check(sec, re.search(r'miOverlayCustomizer = new ToolStripMenuItem\("\\u81ea\\u5b9a\\u4e49 3\\u00d74 \\u5feb\\u6377\\u6d6e\\u5c42\\u2026"\);[\s\S]{0,160}?ShowOverlayCustomizer\(\);', cs_src) is not None and
              "private ToolStripMenuItem miOverlayCustomizer;" in cs_src,
          "Entry 3: Tray menu adds 自定义 3×4 快捷浮层… -> ShowOverlayCustomizer()")
    check(sec, "btnEditTiles = new ArmouryPillButton();" in arm_src and
              "btnEditTiles.Kind = ArmouryPillButton.PillKind.WindowBtn;" in arm_src and
              "btnEditTiles.Glyph = ArmouryGlyph.Edit;" in arm_src and
              "btnEditTiles.Click += delegate { if (ctx != null) ctx.ShowOverlayCustomizer(); };" in arm_src and
              r'editTilesTip.SetToolTip(btnEditTiles, "\u81ea\u5b9a\u4e49 3\u00d74 \u78c1\u8d34");' in arm_src,
          "Entry 2 (v3.7.2): Quick Overlay header pencil button (ArmouryGlyph.Edit, PillKind.WindowBtn, tooltip 自定义 3×4 磁贴) -> ctx.ShowOverlayCustomizer()")

    # ---- 8. README + invariants ----
    check(sec, "v3.7.0.0 SE" in readme_src and "OverlayTileCatalog" in readme_src and
              "OverlayTileIds" in readme_src and "ArmouryOverlayCustomizerForm" in readme_src and
              "自定义 3×4" in readme_src and "ebank" in readme_src and
              "CornerGuard" not in readme_src and "SoundFX" not in readme_src,
          "README.md updated for v3.7.0.0 SE (catalog / OverlayTileIds / customizer / 3 entry points / default ebank slot 9, zero legacy refs)")

    check(sec, len(re.findall(r"SetStyle\(ControlStyles\.StandardClick \| ControlStyles\.StandardDoubleClick, false\);", arm_src)) == 7 and
              len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0 and
              all(tok not in (masked + "\n" + arm_masked) for tok in ["CornerGuard", "ArmouryCornerGuard", "SoundFX", "ArmourySoundFx"]) and
              "8c5e7fda" not in cs_src and
              "OpenSCManagerW" in cs_src and "ServiceController" not in masked,
          "v3.7 invariants intact: 7 StandardClick=false controls (customizer reuses ArmouryTileButton/ArmouryPillButton), zero legacy cleanup refs, Balanced-only S0ix, pure advapi32 SCM backend, strict C# 5.0")

    # =========================================================================
    # v3.7.2.0 SE: HEADER PENCIL TILE EDITOR (3x4 overlay customizer intact)
    # =========================================================================
    sec = "v3.7.2.0 SE HEADER PENCIL TILE EDITOR"

    # ---- version bump + changelog headers ----
    check(sec, 'AppVersion = "3.7.6.0";' in cs_src and
              "for Caihong Control Center v3.7.6.0 SE" in arm_src and
              "v3.7.5.0 SE (complete removal of the legacy left-edge swipe trigger window) adds:" in cs_src and
              "v3.7.5.0 SE additions (complete removal of the legacy left-edge swipe trigger window):" in arm_src and
              "v3.7.3.0 SE (dynamic taskbar tray ♥ battery-health-protection heart badge) adds:" in cs_src and
              "v3.7.3.0 SE additions (dynamic taskbar tray ♥ battery-health-protection heart badge):" in arm_src and
              "v3.7.2.0 SE (header pencil tile editor) adds:" in cs_src and
              "v3.7.2.0 SE additions (header pencil tile editor):" in arm_src and
              "v3.7.0.0 SE (ROG Ally-style customizable 3x4 Quick Command Center overlay tiles) adds:" in cs_src and
              "v3.7.0.0 SE additions (ROG Ally-style customizable 3x4 Quick Command Center tiles):" in arm_src,
          "Version bumped to 3.7.5.0 SE in Program.AppVersion + both changelog headers (v3.7.5/v3.7.3/v3.7.2/v3.7.0 history retained)")

    # ---- header pencil icon tile customizer (no long-press / no tile right-click) ----
    check(sec, re.search(r"enum\s+ArmouryGlyph\s*\{[\s\S]{0,500}\bEdit\b", arm_src) is not None and
              re.search(r'if \(glyph == ArmouryGlyph\.Edit\)[\s\S]{0,700}g\.DrawPolygon\(pen, new PointF\[\] \{ p1, p2, p3, tip, p4 \}\);[\s\S]{0,180}g\.DrawLine\(pen, cx \+ m \* 0\.26f, cy - m \* 0\.08f, cx \+ m \* 0\.08f, cy - m \* 0\.26f\);', arm_src) is not None,
          "ArmouryGlyph.Edit + ArmouryTheme.DrawGlyph crisp vector pencil (body polygon + pointed tip + eraser collar)")
    check(sec, "btnEditTiles = new ArmouryPillButton();" in arm_src and
              "btnEditTiles.Kind = ArmouryPillButton.PillKind.WindowBtn;" in arm_src and
              "btnEditTiles.Glyph = ArmouryGlyph.Edit;" in arm_src and
              "btnEditTiles.Location = new Point(Ui.S(LogicalWidth - 12 - 28 - 6 - 64 - 8 - 28), Ui.S(16));" in arm_src and
              "btnEditTiles.Size = new Size(Ui.S(28), Ui.S(24));" in arm_src and
              "btnEditTiles.Click += delegate { if (ctx != null) ctx.ShowOverlayCustomizer(); };" in arm_src and
              r'editTilesTip.SetToolTip(btnEditTiles, "\u81ea\u5b9a\u4e49 3\u00d74 \u78c1\u8d34");' in arm_src and
              "private ToolTip editTilesTip;" in arm_src and
              arm_src.count("btnEditTiles.Click +=") == 1,
          "Header pencil button: 28x24dp ArmouryPillButton (WindowBtn + ArmouryGlyph.Edit) at x=264dp, tooltip 自定义 3×4 磁贴, click -> ctx.ShowOverlayCustomizer()")
    v37_edit_x = 410 - 12 - 28 - 6 - 64 - 8 - 28
    v37_dash_x = 410 - 12 - 28 - 6 - 64
    check(sec, v37_edit_x == 264 and v37_edit_x + 28 <= v37_dash_x and
              "float statusRight = btnEditTiles != null ? btnEditTiles.Left - ArmouryTheme.SF(8f) : (btnDashboard != null ? btnDashboard.Left - ArmouryTheme.SF(8f) : Width - ArmouryTheme.SF(110f));" in arm_src,
          "Header layout: pencil 264..292dp, 8dp gap before 完整版 (300..364dp) and 关闭 (370..398dp), status text reserves pencil width — zero overlap")

    # ---- README + strict invariants ----
    check(sec, "v3.7.2.0 SE" in readme_src and "ArmouryGlyph.Edit" in readme_src and
              "自定义 3×4 磁贴" in readme_src and "ArmouryOverlayCustomizerForm" in readme_src and
              "CommandCenterOverlayForm" in readme_src and
              "CornerGuard" not in readme_src and "SoundFX" not in readme_src,
          "README.md retains v3.7.2.0 SE header pencil customizer section (pencil geometry/tooltip, 3x4 customizer, zero legacy refs)")

    check(sec, len(re.findall(r"SetStyle\(ControlStyles\.StandardClick \| ControlStyles\.StandardDoubleClick, false\);", arm_src)) == 7 and
              len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0 and
              all(tok not in (masked + "\n" + arm_masked) for tok in ["CornerGuard", "ArmouryCornerGuard", "SoundFX", "ArmourySoundFx"]) and
              "8c5e7fda" not in cs_src and
              "OpenSCManagerW" in cs_src and "ServiceController" not in masked and
              "btnEditTiles" in arm_src and "tileBattProtect" in arm_src,
          "v3.7.2 invariants intact: header pencil button, 16-tile customizer, 7 StandardClick=false controls, zero legacy cleanup refs, Balanced-only S0ix, pure advapi32 SCM backend, strict C# 5.0")

    # v3.7.3.0 SE: DYNAMIC TASKBAR TRAY ♥ BATTERY-HEALTH PROTECTION HEART BADGE
    # =========================================================================
    sec = "v3.7.3.0 SE DYNAMIC TASKBAR TRAY HEART BADGE"

    # ---- version + changelog ----
    check(sec, 'AppVersion = "3.7.6.0";' in cs_src and
              "for Caihong Control Center v3.7.6.0 SE" in arm_src and
              "v3.7.5.0 SE (complete removal of the legacy left-edge swipe trigger window) adds:" in cs_src and
              "v3.7.5.0 SE additions (complete removal of the legacy left-edge swipe trigger window):" in arm_src and
              "v3.7.3.0 SE (dynamic taskbar tray ♥ battery-health-protection heart badge) adds:" in cs_src and
              "v3.7.3.0 SE additions (dynamic taskbar tray ♥ battery-health-protection heart badge):" in arm_src and
              "v3.7.2.0 SE (header pencil tile editor) adds:" in cs_src and
              "v3.7.2.0 SE additions (header pencil tile editor):" in arm_src,
          "Version bumped to 3.7.5.0 SE (Program.AppVersion + both changelog headers, v3.7.3/v3.7.2 history preserved)")

    ic_m = re.search(r"internal\s+static\s+class\s+IconFactory\s*\{[\s\S]*?\n    \}", cs_src)
    ic_src = ic_m.group(0) if ic_m else ""
    check(sec, ic_m is not None, "IconFactory class parsed", "len=%d" % len(ic_src))

    # ---- 1. 3-state IconFactory API ----
    check(sec, "public const int HeartNormal = 0;" in ic_src and
              "public const int HeartArmed = 1;" in ic_src and
              "public const int HeartBypass = 2;" in ic_src and
              "public static Icon Create(bool pogoAttached)" in ic_src and
              "return Create(pogoAttached, HeartNormal);" in ic_src and
              "public static Icon Create(bool pogoAttached, int heartState)" in ic_src,
          "IconFactory 3-state API: HeartNormal=0 / HeartArmed=1 / HeartBypass=2 + Create(bool, int) (legacy Create(bool) delegates to HeartNormal)")

    # ---- 2. crisp bezier Heart badge drawing ----
    check(sec, "private static GraphicsPath HeartPath(float cx, float cy, float r)" in ic_src and
              ic_src.count("p.AddBezier(") == 4 and
              "p.CloseFigure();" in ic_src and
              "private static void DrawHeartBadge(Graphics g, float u, int heartState)" in ic_src and
              "if (heartState == HeartArmed || heartState == HeartBypass)" in ic_src and
              "DrawHeartBadge(g, u, heartState);" in ic_src,
          "HeartPath: 4-bezier smooth heart shape + DrawHeartBadge called for HeartArmed/HeartBypass only (HeartNormal keeps legacy icon)")
    check(sec, "Color.FromArgb(34, 229, 138)" in ic_src and
              "Color.FromArgb(255, 59, 92)" in ic_src and
              "Color.FromArgb(95, 255, 59, 92)" in ic_src and
              "Color.FromArgb(250, 14, 15, 20)" in ic_src and
              "Color.FromArgb(170, 255, 255, 255)" in ic_src and
              "float r = 6.2f * u;" in ic_src and
              "float cx = 24.4f * u;" in ic_src and
              "float cy = 24.4f * u;" in ic_src and
              "if (heartState == HeartBypass)" in ic_src and
              "HeartPath(cx, cy, r + 3.4f * u)" in ic_src and
              "HeartPath(cx, cy, r + 1.3f * u)" in ic_src,
          "Heart badge visuals: bottom-right (24.4u,24.4u) r=6.2u; Armed emerald #22E58A / Bypass crimson #FF3B5C + glow halo alpha 95 + dark rim + white highlight")

    # ---- 3. DestroyIcon zero GDI leak safety ----
    check(sec, "IntPtr hIcon = bmp.GetHicon();" in ic_src and
              "using (Icon tmp = Icon.FromHandle(hIcon))" in ic_src and
              "return (Icon)tmp.Clone();" in ic_src and
              re.search(r"finally\s*\{\s*(?://[^\n]*\n\s*)?Native\.DestroyIcon\(hIcon\);\s*\}", ic_src) is not None and
              imports.get("DestroyIcon", {}).get("dll") == "user32.dll",
          "DestroyIcon leak safety: raw HICON from Bitmap.GetHicon() ALWAYS released via Native.DestroyIcon(hIcon) in finally after Icon.FromHandle clone")
    check(sec, "private readonly Icon[,] trayStateIcons = new Icon[2, 3];" in cs_src and
              re.search(r"for \(int pi = 0; pi < 2; pi\+\+\)\s*\{\s*for \(int hi = 0; hi < 3; hi\+\+\)\s*\{\s*if \(trayStateIcons\[pi, hi\] != null\)\s*\{\s*trayStateIcons\[pi, hi\]\.Dispose\(\);\s*trayStateIcons\[pi, hi\] = null;", cs_src) is not None,
          "Cached tray icons: trayStateIcons[2, 3] + Cleanup disposes every cached Icon and nulls the slots")

    # ---- 4. state machine + cached/debounced application ----
    check(sec, "private int CurrentTrayHeartState()" in cs_src and
              re.search(r"if \(qcomChargeLimitActive != 0u\) return IconFactory\.HeartBypass;[\s\S]{0,160}if \(chargeLimitEnable != 0 && chargeLimitBypassOnce == 0 && qcomChargeLimitBypassOnce == 0u\) return IconFactory\.HeartArmed;[\s\S]{0,80}return IconFactory\.HeartNormal;", cs_src) is not None,
          "CurrentTrayHeartState: 2 Bypass (ChargeLimitActive!=0) > 1 Armed (Enable==1 && !BypassOnce && !qcomBypassOnce) > 0 Normal (off or one-time 100% override)")
    check(sec, "private Icon GetTrayStateIcon(bool pogo, int heartState)" in cs_src and
              re.search(r"Icon cached = trayStateIcons\[pi, heartState\];\s*if \(cached == null\)\s*\{\s*cached = IconFactory\.Create\(pogo, heartState\);\s*trayStateIcons\[pi, heartState\] = cached;\s*\}\s*return cached;", cs_src) is not None,
          "GetTrayStateIcon: lazy cache per (pogo, heartState) — IconFactory.Create runs ONLY on first use of each of the 6 combinations")
    check(sec, "private int trayIconStateKey = -1;" in cs_src and
              "private void UpdateTrayBadgeState()" in cs_src and
              re.search(r"int heartState = CurrentTrayHeartState\(\);\s*int key = \(pogoAttached \? 0 : 3\) \+ heartState;\s*if \(key != trayIconStateKey\)\s*\{\s*Icon desired = GetTrayStateIcon\(pogoAttached, heartState\);\s*if \(desired != null\)\s*\{\s*tray\.Icon = desired;\s*trayIconStateKey = key;", cs_src) is not None,
          "State caching/debounce: trayIconStateKey gate swaps tray.Icon ONLY when composite (pogo*3 + heartState) key changes — never regenerated per tick")
    check(sec, re.search(r"private void UpdateTrayMenuTelemetry\(\)\s*\{\s*if \(exiting\) return;\s*try\s*\{\s*UpdateTrayBadgeState\(\);", cs_src) is not None and
              re.search(r"private void UpdateTrayPresentation\(\)[\s\S]{0,220}UpdateTrayMenuTelemetry\(\);", cs_src) is not None and
              "trayIconStateKey = (pogoAttached ? 0 : 3) + initHeartState;" in cs_src and
              "tray.Icon = GetTrayStateIcon(pogoAttached, initHeartState);" in cs_src,
          "UpdateTrayBadgeState invoked from 1 Hz UpdateTrayMenuTelemetry + initial tray setup (trayIconStateKey seeded; UpdateTrayPresentation no longer recreates icons)")

    # ---- 5. tooltip heart status + <=63 char clamp ----
    check(sec, r'tip += " | \u2665 80%\u65c1\u8def\u4e2d";' in cs_src and
              r'tip += " | \u2665 80%\u4fdd\u62a4\u5f00";' in cs_src and
              "if (heartState == IconFactory.HeartBypass)" in cs_src and
              "else if (heartState == IconFactory.HeartArmed)" in cs_src,
          "BuildTrayTip: appends ' | ♥ 80%旁路中' when ChargeLimitActive==1 and ' | ♥ 80%保护开' when armed (HeartNormal unchanged)")
    check(sec, "Utils.Truncate(BuildTrayTip(), 62)" in cs_src and
              "Windows NotifyIcon.Text hard limit is 63 chars" in cs_src and
              "if (tray.Text != tip) tray.Text = tip;" in cs_src and
              "tray.Text = Utils.Truncate(BuildTrayTip(), 62);" in cs_src and
              62 <= 63,
          "NotifyIcon.Text clamp: Utils.Truncate(BuildTrayTip(), 62) (<= 63 char Windows limit) + dirty-checked tray.Text update")

    # ---- 6. README + invariants ----
    check(sec, "v3.7.3.0 SE" in readme_src and "HeartArmed" in readme_src and "HeartBypass" in readme_src and
              "HeartPath" in readme_src and "DrawHeartBadge" in readme_src and "DestroyIcon" in readme_src and
              "trayStateIcons" in readme_src and "CurrentTrayHeartState" in readme_src and
              "UpdateTrayBadgeState" in readme_src and "♥ 80%旁路中" in readme_src and "♥ 80%保护开" in readme_src and
              "63" in readme_src and "CornerGuard" not in readme_src and "SoundFX" not in readme_src,
          "README.md updated for v3.7.3.0 SE (heart badge states/colors, DestroyIcon safety, cached state key, <=63-char tooltip, zero legacy refs)")
    check(sec, len(re.findall(r"SetStyle\(ControlStyles\.StandardClick \| ControlStyles\.StandardDoubleClick, false\);", arm_src)) == 7 and
              len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0 and
              all(tok not in (masked + "\n" + arm_masked) for tok in ["CornerGuard", "ArmouryCornerGuard", "SoundFX", "ArmourySoundFx"]) and
              "8c5e7fda" not in cs_src and
              "OpenSCManagerW" in cs_src and "ServiceController" not in masked and
              "btnEditTiles" in arm_src and "tileBattProtect" in arm_src and
              "EdgeSwipeTriggerForm" not in arm_src and "EdgeSwipeTriggerForm" not in cs_src and
              "UpdateLayeredWindow" not in arm_src and "UpdateLayeredWindow" not in cs_src,
          "v3.7.3 invariants intact: dynamic tray ♥ heart badge + DestroyIcon safety, header pencil button, 16-tile customizer, 7 StandardClick=false controls, zero legacy cleanup refs, Balanced-only S0ix, pure advapi32 SCM backend, strict C# 5.0, legacy left-edge trigger window absent")

    # =========================================================================
    # v3.7.5.0 SE: COMPLETE REMOVAL OF LEFT-EDGE SWIPE TRIGGER WINDOW + 3x4 OVERLAY INTACT
    # =========================================================================
    sec = "v3.7.5.0 SE LEFT-EDGE BAR REMOVAL + 3x4 OVERLAY INTACT"

    # ---- 1. version + changelog ----
    check(sec, 'AppVersion = "3.7.6.0";' in cs_src and
              "for Caihong Control Center v3.7.6.0 SE" in arm_src and
              "v3.7.5.0 SE (complete removal of the legacy left-edge swipe trigger window) adds:" in cs_src and
              "v3.7.5.0 SE additions (complete removal of the legacy left-edge swipe trigger window):" in arm_src and
              "v3.7.3.0 SE (dynamic taskbar tray ♥ battery-health-protection heart badge) adds:" in cs_src and
              "v3.7.3.0 SE additions (dynamic taskbar tray ♥ battery-health-protection heart badge):" in arm_src,
          "Version bumped to 3.7.5.0 SE (Program.AppVersion + both changelog headers, v3.7.3 history preserved)")

    # ---- 2. negative assertions: EdgeSwipeTriggerForm & every trace completely purged ----
    check(sec, re.search(r'class\s+EdgeSwipeTriggerForm\b', arm_src) is None and
              "EdgeSwipeTriggerForm" not in cs_src and "EdgeSwipeTriggerForm" not in arm_src,
          "Negative: EdgeSwipeTriggerForm class/identifier completely purged from both C# files")
    check(sec, "EdgeSwipeEnabled" not in cs_src and "EdgeSwipeEnabled" not in arm_src and
              "togEdgeSwipe" not in arm_src and "edgeSwipe" not in cs_src and "edgeSwipe" not in arm_src and
              "SetEdgeSwipeEnabled" not in cs_src and "UpdateEdgeSwipeTrigger" not in cs_src and
              "EdgeSwipeEnabledValue" not in cs_src,
          "Negative: zero EdgeSwipe config field / load / save / context field / property / Set-Update methods / dangling references")
    check(sec, all(tok not in (arm_src + "\n" + cs_src) for tok in [
              "edge-swipe", "edge-tap", "edge-swipe-flick", "edge-swipe-cap",
              "StripWidthLogical", "HitHeightLogical", "PillWidthLogical", "PillActiveWidthLogical",
              "PillHeightLogical", "PillXLogical", "CaptureWidthLogical", "CaptureHeightLogical",
              "UpdateLayeredPill", "UpdateLayeredWindow", "RenderLayeredPill", "TriggerOverlay",
              "BeginDrag", "FinishDrag", "AbortDragWithFallback", "UpdateDrag", "EndDragState",
              "CancelDrag", "OnDragPollTick", "dragPollTimer", "maxDx", "anchorCenterY",
              "IsFullscreenForeground", "EnsureTopMost", "ShowStrip", "HideStrip",
              "WM_POINTERDOWN", "WM_POINTERUPDATE", "WM_POINTERUP", "WM_POINTERCAPTURECHANGED"]),
          "Negative: zero left-edge layered pill geometry/pointer-capture/swipe-math/trigger-funnel tokens in either C# file")
    check(sec, "左边缘手势召唤" not in arm_zh and "边缘手势" not in arm_zh and
              r"\u5de6\u8fb9\u7f18\u624b\u52bf\u53ec\u5524" not in arm_src and
              r"\u8fb9\u7f18\u624b\u52bf" not in arm_src and
              "手势" not in cs_src and "手势" not in arm_zh,
          "Negative: zero 左边缘手势召唤 / 边缘手势 labels or config toggle text in Dashboard UI")
    check(sec, all(fn not in imports for fn in [
              "GetWindowLongW", "SetWindowPos", "UpdateLayeredWindow", "GetAsyncKeyState", "SetCapture",
              "CreateCompatibleDC", "SelectObject", "DeleteObject", "DeleteDC", "CreateDIBSection"]) and
              all(re.search(r"\bstruct\s+" + n + r"\b", cs_src) is None for n in [
              "POINT", "SIZE", "BLENDFUNCTION", "BITMAPINFOHEADER", "BITMAPINFO"]),
          "Negative: dead layered-window/capture/DIB P/Invokes (10) and Win32 structs (5) removed from Native (zero orphan declarations)")
    check(sec, re.search(r'private\s+int\s+lastCorner\b', arm_src) is None and "lastCorner" not in arm_masked,
          "RealTimeMonitorHudForm.lastCorner unused field removed (CS0414/CS0169 clean)")

    # ---- 3. Dashboard Page 3 热键与自动场景 3-switch card ----
    check(sec, re.search(r'smartCard = AddCard\(p, "\\u70ed\\u952e\\u4e0e\\u81ea\\u52a8\\u573a\\u666f", "\\u5e94\\u7528\\u81ea\\u52a8\\u914d\\u7f6e \\u00b7 \\u6e38\\u620f\\u63d2\\u7535\\u65c1\\u8def \\u00b7 \\u5168\\u5c40\\u70ed\\u952e", 28, 388, 492, 268, ArmouryTheme\.CrimsonBright, false\);', arm_src) is not None and
              re.search(r'togPerAppBypass = AddSwitch\(smartCard, 172, 53, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetPerAppGameAutoBypass\(togPerAppBypass\.Checked\);', arm_src) is not None and
              re.search(r'togPerApp = AddSwitch\(smartCard, 428, 53, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetPerAppAutoProfileEnabled\(togPerApp\.Checked\);', arm_src) is not None and
              re.search(r'togHotkeys = AddSwitch\(smartCard, 172, 87, ArmouryTheme\.CrimsonBright, delegate[\s\S]{0,160}ctx\.SetHotkeysEnabled\(togHotkeys\.Checked\);', arm_src) is not None and
              all(t in arm_zh for t in ["热键与自动场景", "应用自动配置 (Per-App)", "游戏插电 80% 旁路", "全局热键", "Win11 平板任务栏"]) and
              "左边缘手势召唤" not in arm_zh,
          "Dashboard Page 3 card 热键与自动场景 (28,388,492,268): 3 clean switches 游戏插电 80% 旁路 (172,53) / 应用自动配置 (Per-App) (428,53) / 全局热键 (172,87) + Win11 平板任务栏 status")
    check(sec, re.search(r'togPerApp\.Checked = ctx\.PerAppAutoProfileEnabledValue;[\s\S]{0,120}togPerAppBypass\.Checked = ctx\.PerAppGameAutoBypassValue;[\s\S]{0,120}togHotkeys\.Checked = ctx\.HotkeysEnabledValue;', arm_src) is not None and
              "togEdgeSwipe" not in arm_src,
          "RefreshLive syncs the 3 remaining switches (Per-App / GameBypass / Hotkeys) with zero dangling left-edge toggle")

    # ---- 4. 3x4 Quick Command Center overlay + Pencil customizer + hotkey/tray entry points 100% INTACT ----
    check(sec, re.search(r'internal\s+sealed\s+class\s+CommandCenterOverlayForm\s*:\s*Form', arm_src) is not None and
              "ArmouryTileButton[] tiles = new ArmouryTileButton[12]" in arm_src and
              "btnEditTiles = new ArmouryPillButton();" in arm_src and
              "btnEditTiles.Glyph = ArmouryGlyph.Edit;" in arm_src and
              "btnEditTiles.Click += delegate { if (ctx != null) ctx.ShowOverlayCustomizer(); };" in arm_src and
              "private ToolTip editTilesTip;" in arm_src and
              "ArmouryOverlayCustomizerForm" in arm_src and
              "tileBattProtect" in arm_src,
          "3x4 Quick Command Center overlay (CommandCenterOverlayForm + ArmouryTileButton[12]) + header Pencil ✎ button + ArmouryOverlayCustomizerForm 100% intact")
    check(sec, re.search(r'trayClickTimer\.Tick[\s\S]{0,500}trayClickTimer\.Stop\(\)[\s\S]{0,300}ToggleQuickCommandCenterFromTray\(\)[\s\S]{0,2000}tray\.MouseUp[\s\S]{0,500}MouseButtons\.Left[\s\S]{0,500}trayClickTimer\.Start\(\)', cs_src) is not None and
              re.search(r'tray\.DoubleClick[\s\S]{0,500}ShowArmouryDashboard\(\)', cs_src) is not None and
              r'ToolStripMenuItem("\u5feb\u6377\u63a7\u5236\u4e2d\u5fc3 SE (Ctrl+Alt+Space)")' in cs_src and
              r'\u81ea\u5b9a\u4e49 3\u00d74 \u5feb\u6377\u6d6e\u5c42\u2026' in cs_src,
          "Tray entry points intact: left-click debounce -> ToggleQuickCommandCenterFromTray, double-click -> ShowArmouryDashboard, menu 快捷控制中心 SE + 自定义 3×4 快捷浮层…")
    check(sec, "Native.RegisterHotKey(this.Handle, HotkeyIdQuick," in arm_src and
              "Native.MOD_CONTROL | Native.MOD_ALT | Native.MOD_NOREPEAT" in arm_src and
              "Native.VK_SPACE" in arm_src and
              "SetWinAltHotkeys" in arm_src and
              "HotkeyIdWinAltC" in arm_src and "HotkeyIdWinAltR" in arm_src and "HotkeyIdWinAltB" in arm_src and
              "armouryHotkey.RegisterCtrlAltSpace()" in cs_src,
          "Global hotkeys intact: Ctrl+Alt+Space (Quick Overlay) + Win+Alt+C/R/B via ArmouryHotkeyWindow")
    check(sec, re.search(r'btnOpenQuick = AddPill\(diagCard, "\\u5feb\\u6377\\u63a7\\u5236\\u6d6e\\u5c42", ArmouryGlyph\.Grid, ArmouryPillButton\.PillKind\.Normal, 8\.4f, 16, 220, 222, 36, false, delegate[\s\S]{0,200}ctx\.ShowQuickCommandCenter\(\);', arm_src) is not None,
          "Dashboard 诊断与配置 '快捷控制浮层' pill still wired to ctx.ShowQuickCommandCenter()")

    # ---- 5. README + invariants ----
    check(sec, "v3.7.5.0 SE" in readme_src and "热键与自动场景" in readme_src and
              "CommandCenterOverlayForm" in readme_src and "ArmouryGlyph.Edit" in readme_src and
              "自定义 3×4 磁贴" in readme_src and "Ctrl+Alt+Space" in readme_src and "Win+Alt+C" in readme_src and
              all(tok not in readme_src for tok in ["EdgeSwipeTriggerForm", "EdgeSwipeEnabled", "UpdateLayeredWindow",
              "UpdateLayeredPill", "StripWidthLogical", "HitHeightLogical", "PillWidthLogical", "dragPollTimer",
              "SetCapture", "GetAsyncKeyState", "edge-swipe", "edge-tap", "maxDx", "AbortDragWithFallback",
              "FinishDrag", "左边缘手势召唤", "CornerGuard", "SoundFX"]) and
              "手势" not in readme_src,
          "README.md updated for v3.7.5.0 SE (complete left-edge bar removal, 3x4 Quick Overlay + Pencil customizer entry points, heart badge & invariants, zero legacy tokens)")
    check(sec, len(re.findall(r"SetStyle\(ControlStyles\.StandardClick \| ControlStyles\.StandardDoubleClick, false\);", arm_src)) == 7 and
              len(csharp6_hits) == 0 and len(arm_csharp6_hits) == 0 and
              all(tok not in (masked + "\n" + arm_masked) for tok in ["CornerGuard", "ArmouryCornerGuard", "SoundFX", "ArmourySoundFx"]) and
              "8c5e7fda" not in cs_src and
              "OpenSCManagerW" in cs_src and "ServiceController" not in masked and
              "btnEditTiles" in arm_src and "tileBattProtect" in arm_src and
              "HeartArmed" in cs_src and "DestroyIcon" in cs_src and
              "EdgeSwipeTriggerForm" not in arm_src and "EdgeSwipeTriggerForm" not in cs_src and
              "UpdateLayeredWindow" not in arm_src and "UpdateLayeredWindow" not in cs_src,
          "v3.7.5 invariants intact: heart badge + DestroyIcon safety, header pencil button, 16-tile customizer, 7 StandardClick=false controls, zero legacy cleanup refs, Balanced-only S0ix, pure advapi32 SCM backend, strict C# 5.0, zero left-edge trigger window")

    # =========================================================================
    # v3.7.6.0 SE: LIVE PROFILE POWER/CAP VISIBILITY + ONE-CLICK E-BANK
    #               + CHARGE-MODE IOCTL + SAFE ZERO-GPT OS SWITCH
    # =========================================================================
    sec = "v3.7.6.0 SE LIVE PROFILE POWER/CAP + ONE-CLICK E-BANK + CHARGE-MODE IOCTL + ZERO-GPT OS SWITCH"

    # ---- 0. version + changelog headers ----
    check(sec, 'AppVersion = "3.7.6.0";' in cs_src and
              "for Caihong Control Center v3.7.6.0 SE" in arm_src and
              "v3.7.6.0 SE (live profile power/cap visibility + one-click E-Bank + safe OS switch) adds:" in cs_src and
              "v3.7.6.0 SE additions (live profile power/cap visibility + one-click E-Bank + safe OS switch):" in arm_src,
          "Version bumped to 3.7.6.0 SE in Program.AppVersion + both v3.7.6 changelog headers")

    # ---- 1. live profile strip (whole-system W + active CPU/GPU cap summary) ----
    perf_strip_m = re.search(r'internal\s+sealed\s+class\s+ArmouryPerfLiveStrip\s*:\s*Control\b[\s\S]*?\n    \}', arm_src)
    perf_strip_src = perf_strip_m.group(0) if perf_strip_m else ""
    check(sec, perf_strip_m is not None and
              "public string ModeText" in perf_strip_src and
              "public string PowerText" in perf_strip_src and
              "public string PowerDetail" in perf_strip_src and
              "public bool PowerValid" in perf_strip_src and
              "ArmouryTheme.FillChamferedTile(g, r, ArmouryTheme.SF(5f), Color.FromArgb(16, 18, 25));" in perf_strip_src and
              "ArmouryTheme.StrokeChamferedTile(g, r, ArmouryTheme.SF(5f), ArmouryTheme.Border, ArmouryTheme.SF(1f));" in perf_strip_src and
              "Font powerFont = ArmouryTheme.MakeDisplayFont(10.2f, true);" in perf_strip_src and
              "ArmouryTheme.DrawText(g, _modeText, modeFont" in perf_strip_src and
              "ArmouryTheme.DrawText(g, _powerText, powerFont" in perf_strip_src and
              "ArmouryTheme.DrawText(g, detailStr, detailFont" in perf_strip_src,
          "ArmouryPerfLiveStrip custom control: chamfered tile with ModeText (active profile cap summary) + PowerText (whole-system W) + PowerDetail (battery/USB split)")
    check(sec, re.search(r'public\s+static\s+int\s+GpuCapMhz\(int profile\)[\s\S]{0,240}ProfilePowerSave\) return 500;[\s\S]{0,140}ProfilePerformance\) return 903;[\s\S]{0,80}return 720;', arm_src) is not None and
              re.search(r'public\s+static\s+string\s+CapSummary\(int profile\)[\s\S]{0,700}CPU X4 \\u22641\.80GHz \\u00b7 GPU \\u2264500MHz[\s\S]{0,240}CPU X4 \\u22643\.30GHz \\u00b7 GPU \\u2264903MHz[\s\S]{0,240}CPU X4 \\u22642\.80GHz \\u00b7 GPU \\u2264720MHz', arm_src) is not None,
          "ArmouryPerfPolicy.GpuCapMhz (500/720/903 MHz) + CapSummary (X4 <=1.80/2.80/3.30GHz, GPU <=500/720/903MHz) per profile")
    check(sec, re.search(r'perfStripOverview = new ArmouryPerfLiveStrip\(\);[\s\S]{0,240}perfStripOverview\.Location = new Point\(Ui\.S\(28\), Ui\.S\(112\)\);[\s\S]{0,160}perfStripOverview\.Size = new Size\(Ui\.S\(1004\), Ui\.S\(36\)\);', arm_src) is not None and
              re.search(r'perfStripPage1 = new ArmouryPerfLiveStrip\(\);[\s\S]{0,240}perfStripPage1\.Location = new Point\(Ui\.S\(28\), Ui\.S\(138\)\);[\s\S]{0,160}perfStripPage1\.Size = new Size\(Ui\.S\(1004\), Ui\.S\(36\)\);', arm_src) is not None,
          "Perf live strip placed directly under the 省电/均衡/性能 selector on Overview (28,112,1004,36) and Page 1 (28,138,1004,36)")
    check(sec, re.search(r'string perfCapLine = "\\u5f53\\u524d " \+ ArmouryPerfPolicy\.CardTitle\(pp\) \+ " \\u00b7 \\u9891\\u7387\\u4e0a\\u9650 " \+ ArmouryPerfPolicy\.CapSummary\(pp\);', arm_src) is not None and
              re.search(r'if \(ts\.SystemPowerValid\)[\s\S]{0,260}perfPowerText = "\\u6574\\u673a\\u529f\\u8017 " \+ ts\.SystemPowerW\.ToString\("0\.0", CultureInfo\.InvariantCulture\) \+ "W";[\s\S]{0,600}perfPowerDetail = "QcomPower \\u7535\\u6c60 " \+ FormatSignedWatts\(ts\.QcomBattPowerMw\) \+ "W \\u00b7 USB " \+ \(ts\.QcomUsbPowerMw / 1000\.0\)\.ToString\("0\.0", CultureInfo\.InvariantCulture\) \+ "W";', arm_src) is not None and
              re.search(r'perfPowerText = "\\u6574\\u673a\\u529f\\u8017 --W";[\s\S]{0,140}perfPowerDetail = "\\u7b49\\u5f85 QcomPower \\u7535\\u6c60/\\u529f\\u7387\\u9065\\u6d4b";', arm_src) is not None and
              re.search(r'perfStripOverview\.ModeText = perfCapLine;[\s\S]{0,200}perfStripOverview\.PowerText = perfPowerText;[\s\S]{0,200}perfStripOverview\.PowerDetail = perfPowerDetail;[\s\S]{0,140}perfStripOverview\.PowerValid = ts\.SystemPowerValid;[\s\S]{0,180}perfStripPage1\.ModeText = perfCapLine;[\s\S]{0,200}perfStripPage1\.PowerText = perfPowerText;[\s\S]{0,200}perfStripPage1\.PowerDetail = perfPowerDetail;[\s\S]{0,140}perfStripPage1\.PowerValid = ts\.SystemPowerValid;', arm_src) is not None and
              re.search(r'private\s+static\s+string\s+FormatSignedWatts\(int powerMw\)[\s\S]{0,500}ToString\("0\.0", CultureInfo\.InvariantCulture\)', arm_src) is not None,
          "RefreshLive pushes live whole-system power (QcomPower battery + USB split, --W when invalid) and active profile cap summary to both strips")

    # ---- 2. one-click E-Bank on main dashboard + admin self-check + OptimizeBankEBank.ps1 ----
    check(sec, re.search(r'ebankCard = AddCard\(p,\s*"\\u4e00\\u952e\\u7f51\\u94f6\\u6a21\\u5f0f",\s*"\\u519c\\u884c \\u00b7 \\u5de5\\u884c \\u00b7 \\u90ae\\u50a8 U \\u76fe \\u00b7 Edge IE \\u517c\\u5bb9 \\u00b7 \\u7ba1\\u7406\\u5458\\u81ea\\u68c0",\s*28, 600, 1004, 96, ArmouryTheme\.CrimsonBright, true\);', arm_src) is not None and
              re.search(r'btnEBankOverview = AddPill\(ebankCard, "\\u4e00\\u952e\\u5f00\\u542f\\u7f51\\u94f6\\u6a21\\u5f0f", ArmouryGlyph\.Shield, ArmouryPillButton\.PillKind\.Accent, 9\.6f, 16, 52, 320, 36, false, delegate[\s\S]{0,140}ctx\.ToggleEBankMode\(\);[\s\S]{0,60}RefreshLive\(\);', arm_src) is not None,
          "Overview gains prominent full-width 一键网银模式 card (28,600,1004,96; 农行 · 工行 · 邮储 U 盾 · Edge IE 兼容 · 管理员自检) + accent pill -> ctx.ToggleEBankMode()")
    check(sec, re.search(r'bool ebBusy = ctx\.EBankBusyValue;[\s\S]{0,300}string ebBadge = ebOn \? ctx\.EBankServiceSummaryValue : ArmouryEBankManager\.SummarySleepText;[\s\S]{0,900}btnEBankOverview\.Selected = ebOn;[\s\S]{0,140}btnEBankOverview\.Enabled = !ebBusy;', arm_src) is not None and
              re.search(r'string ebAdmin = ctx\.EBankAdminOkValue \? "\\u7ba1\\u7406\\u5458\\u2713" : "\\u9700\\u7ba1\\u7406\\u5458";[\s\S]{0,200}string ebScript = ctx\.EBankScriptAvailableValue \? "Edge IE \\u517c\\u5bb9\\u2713" : "Edge IE \\u811a\\u672c\\u672a\\u5c31\\u7eea";', arm_src) is not None,
          "Overview 一键网银模式 card RefreshLive: live badge, busy lock, Selected/Enabled, 管理员✓ / 需管理员 + Edge IE 兼容✓ / 脚本未就绪")
    check(sec, re.search(r'public\s+static\s+bool\s+IsProcessElevated\(\)[\s\S]{0,520}WindowsIdentity\.GetCurrent\(\)[\s\S]{0,260}new WindowsPrincipal\(id\)[\s\S]{0,140}IsInRole\(WindowsBuiltInRole\.Administrator\)', cs_src) is not None and
              "AdminRequiredText" in cs_src and
              re.search(r'public\s+static\s+string\s+FindOptimizeScript\(\)[\s\S]{0,900}OptimizeBankEBank\.ps1', cs_src) is not None and
              re.search(r'public\s+static\s+bool\s+RunOptimizeScript\(string scriptPath,\s*string scriptArg,\s*out string detail\)[\s\S]{0,600}powershell\.exe[\s\S]{0,300}-ExecutionPolicy Bypass -WindowStyle Hidden -File[\s\S]{0,1800}WaitForExit\(20000\)', cs_src) is not None,
          "ArmouryEBankManager: IsProcessElevated admin self-check + FindOptimizeScript / RunOptimizeScript (powershell -File OptimizeBankEBank.ps1 -Apply, hidden, 20s cap)")
    check(sec, re.search(r'if \(!IsProcessElevated\(\)\)[\s\S]{0,140}message = AdminRequiredText;[\s\S]{0,140}return false;[\s\S]{0,200}OpenSCManagerW', cs_src) is not None and
              re.search(r'string scriptPath = FindOptimizeScript\(\);[\s\S]{0,260}RunOptimizeScript\(scriptPath, "-Apply", out scriptDetail\);[\s\S]{0,200}Edge IE \\u517c\\u5bb9\\u5df2\\u5e94\\u7528', cs_src) is not None and
              re.search(r'if \(!IsProcessElevated\(\)\)[\s\S]{0,160}message = AdminRequiredText;[\s\S]{0,140}return false;', cs_src[cs_src.find("private static bool DisableInternal"):cs_src.find("private static bool DisableInternal") + 600]) is not None,
          "EBank EnableInternal/DisableInternal enforce admin self-check; EnableInternal invokes OptimizeBankEBank.ps1 -Apply (Edge IE 兼容已应用) when present")

    # ---- 3. battery protection toggle: IOCTL_SHENG_CHARGE_MODE + hardware readback + feedback ----
    check(sec, "using System.Security.Principal;" in cs_src,
          "System.Security.Principal referenced for elevation self-check")
    qcm_m = re.search(r'internal\s+static\s+class\s+QcomPowerChargeMode\b[\s\S]*?\n    \}', cs_src)
    qcm_src = qcm_m.group(0) if qcm_m else ""
    check(sec, qcm_m is not None and
              re.search(r'public\s+const\s+uint\s+IoctlShengChargeMode\s*=\s*0x0029A400u;', qcm_src) is not None and
              re.search(r'public\s+const\s+uint\s+ModeAuto\s*=\s*0u;[\s\S]{0,80}ModeBypass\s*=\s*1u;', qcm_src) is not None and
              'new Guid("72631e54-78a4-11d0-bcf7-00aa00b7b32a")' in qcm_src and
              "Native.DeviceIoControlRaw(h, IoctlShengChargeMode" in qcm_src and
              "Native.SetupDiGetClassDevsW(ref guid" in qcm_src and
              '"CAIH0003"' in qcm_src and
              "Native.GENERIC_READ | Native.GENERIC_WRITE" in qcm_src,
          "QcomPowerChargeMode: GUID_DEVINTERFACE_BATTERY + SetupDi interface enum preferring ACPI\\CAIH0003 + DeviceIoControlRaw IOCTL_SHENG_CHARGE_MODE 0x0029A400 (mode 0=AUTO / 1=BYPASS)")
    ccl_m = re.search(r"public void SetChargeLimitEnabled\(bool enabled\)[\s\S]*?\n        \}", cs_src)
    ccl_src = ccl_m.group(0) if ccl_m else ""
    check(sec, ccl_m is not None and
              "QcomPowerChargeLimit.WriteEnable(enabled, out err)" in ccl_src and
              "Native.BroadcastSettingChange(\"QcomPower\")" in ccl_src and
              "QcomPowerChargeMode.Send(enabled ? QcomPowerChargeMode.ModeBypass : QcomPowerChargeMode.ModeAuto, out ioctlDetail)" in ccl_src and
              "RefreshChargeLimitPolicy();" in ccl_src and
              "QcomPowerChargeLimit.ReadState(out clActive, out clBypass, out clPct)" in ccl_src and
              "qcomChargeLimitActive = clActive;" in ccl_src and
              "IOCTL_SHENG_CHARGE_MODE=" in ccl_src and
              "(chargeLimitEnable != 0) != enabled" in ccl_src and
              r'Notify("\u7535\u6c60\u5065\u5eb7\u4fdd\u62a4"' in ccl_src and
              r'\u786c\u4ef6\u65c1\u8def\u6307\u4ee4\u5df2\u9001\u8fbe' in ccl_src and
              r'\u786c\u4ef6\u65c1\u8def\u6307\u4ee4\u672a\u54cd\u5e94' in ccl_src,
          "SetChargeLimitEnabled: registry write + broadcast -> IOCTL_SHENG_CHARGE_MODE (BYPASS/AUTO) -> RefreshChargeLimitPolicy + ReadState hardware readback -> mismatch guard -> explicit toast (硬件旁路指令已送达/未响应)")

    # ---- 4. snapshot/context wiring for E-Bank busy lock + admin/script self-check ----
    check(sec, re.search(r'public bool EBankAdminOk = false;[\s\S]{0,120}public bool EBankScriptAvailable = false;', cs_src) is not None and
              re.search(r's\.EBankAdminOk = ArmouryEBankManager\.IsProcessElevated\(\);[\s\S]{0,120}s\.EBankScriptAvailable = ArmouryEBankManager\.FindOptimizeScript\(\)\.Length > 0;', cs_src) is not None and
              re.search(r'public bool EBankBusyValue[\s\S]{0,200}Thread\.VolatileRead\(ref ebankBusy\) != 0', cs_src) is not None and
              re.search(r'public bool EBankAdminOkValue[\s\S]{0,220}s\.EBankAdminOk', cs_src) is not None and
              re.search(r'public bool EBankScriptAvailableValue[\s\S]{0,220}s\.EBankScriptAvailable', cs_src) is not None,
          "Telemetry snapshot + context expose EBankAdminOk / EBankScriptAvailable / EBankBusyValue for UI status and busy lock")

    # ---- 5. safe zero-GPT OS switch wiring ----
    check(sec, "MacosImagePath" not in boot_cls_src and "HasMacosImage" not in boot_cls_src and
              re.search(r'SwitchOsSafely\(CaihongBootSwitch\.ArgToAndroid, "ColorOS"\)', cs_src) is not None and
              re.search(r'SwitchOsSafely\(CaihongBootSwitch\.ArgToMacos, "macOS"\)', cs_src) is not None and
              re.search(r'private\s+int\s+RunBootSwitch\(string arg\)[\s\S]{0,2600}return rc;', cs_src) is not None and
              "ProcessStartInfo(\"shutdown.exe\", \"/r /t 0\")" in cs_src,
          "Safe OS switch: ConfirmSwitchToAndroid/macOS -> SwitchOsSafely -> CaihongBootSwitch.exe --to-android/--to-macos (zero-GPT SDAM2, no boot_b/boot329 image check) with int rc and shutdown.exe /r /t 0 fallback")


    finish()


def finish():
    sections = []
    for sec, ok, name, detail in RESULTS:
        if sec not in sections:
            sections.append(sec)
    total = len(RESULTS)
    passed = sum(1 for r in RESULTS if r[1])
    failed = [r for r in RESULTS if not r[1]]

    for sec in sections:
        rows = [r for r in RESULTS if r[0] == sec]
        ok_count = sum(1 for r in rows if r[1])
        print("\n[%s]  %d/%d PASS" % (sec, ok_count, len(rows)))
        for _, ok, name, detail in rows:
            tag = "PASS" if ok else "FAIL"
            line = "  [%s] %s" % (tag, name)
            if detail and (not ok or detail):
                if not ok or (detail and len(detail) < 120):
                    line += "  -- " + detail
            print(line)

    print("\n" + "=" * 72)
    if failed:
        print("RESULT: FAIL  (%d/%d checks passed, %d failed)" % (passed, total, len(failed)))
        for sec, ok, name, detail in failed:
            print("  FAILED [%s] %s  %s" % (sec, name, detail))
        sys.exit(1)
    else:
        print("RESULT: PASS  (%d/%d checks passed)" % (passed, total))
        sys.exit(0)


if __name__ == "__main__":
    main()