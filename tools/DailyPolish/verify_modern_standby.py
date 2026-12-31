#!/usr/bin/env python3
"""
verify_modern_standby.py
Static verification suite for:
  - tools/DailyPolish/OptimizeModernStandby.ps1
      Modern Standby (S0ix) audit / apply / restore helper with JSON backup.
  - tools/DailyPolish/VerifyDpAndComms.ps1
      Read-only live verification helper for Type-C DP Alt-Mode, Camera and Bluetooth HFP / Audio.

The suite is purely static / lexical (no tablet, no PowerShell required):
  1. File / encoding hygiene: exists, pure ASCII (PS 5.1 codepage-safe), no BOM.
  2. PowerShell lexer hygiene: unterminated strings / comments / here-strings, balanced
     braces / parens / brackets, no PS7-only operators ('??', '?.', '&&', '||', '?'),
     no PS7-only parameters, every function defined once and actually called.
  3. OptimizeModernStandby.ps1 behavioral assertions:
       - CLI surface (-CheckOnly / -Apply / -Restore / -BackupPath / AcConnectivityStandby /
         StandbyIdleAcSeconds / StandbyIdleDcSeconds), mutual exclusion + exit codes.
       - Audit commands (powercfg /a, /requests, /devicequery wake_armed, /sleepstudy /xml /duration 3).
       - SleepStudy XML parsing (ScenarioInstance / TopOffender / mWh/h / %/h).
       - Power setting specs: ConnectivityInStandby DC=0 / AC configurable, RTCWAKE 0/0,
         LIDACTION 1/1, STANDBYIDLE configurable, HIBERNATEIDLE 0/0.
       - Registry targets: Maintenance WakeUp=0, WCN7850 *WakeOnMagicPacket=0, *WakeOnPattern=0,
         wowEnable=0, Set-NetAdapterPowerManagement Disabled/NoRestart.
       - WCN7850 PCIe ASPM opt-out guard is READ-ONLY (never written by any write cmdlet).
       - Full JSON backup: saved BEFORE any modification, snapshot has Exists/Kind/Value,
         existing backup preserved (never overwritten / corrupt backup refused), Restore covers
         every value including removing values that did not exist before Apply.
       - Hibernate is NEVER enabled (no 'powercfg /h', no HibernateEnabled writes).
       - Protected services (DisplayEnhancementService, SensrSvc, SensorService, CaihongPogo)
         are NEVER disabled, stopped or reconfigured.
       - Result framework (Add-Result / $script:Counts / exit 1 / exit 0 / Invoke-Main).
  4. VerifyDpAndComms.ps1 behavioral assertions:
       - CLI surface (-CheckOnly / -TestCamera / -TestBluetooth / -TestDp / log path defaults),
         run-all default logic, exit code reflects FAIL count.
       - Strictly READ-ONLY: zero registry / service / process / file write cmdlets, no pnputil /
         shutdown / reg add / reg delete / powercfg /set / sc.exe / Set-NetAdapter* anywhere in
         executable code; no Administrator requirement.
       - Log reads use FileShare.ReadWrite | Delete and FileAccess.Read.
       - DP section: QcomUsb + Adreno750 Target 1 + EnumDisplayDevices C# probe + DP audio endpoints.
       - Camera section: QcomCamera 5.1.0.0 PnP, logs (caihong_cam_stream.log / qcomcamera.log),
         [CAM_AE_AWB] AE/AWB thresholds, preview frames, DirectShow/WinRT/Ks capture enumeration.
       - Bluetooth / Audio section: QcomBt7850 2.2.5.1, HFP/Hands-Free endpoint enumeration,
         CaihongAudio 1.2.8.0, SwapLR/EqPreset, 6-speaker render endpoint format (2ch/48000/16bit),
         [AMP] AW88261 probe 0x3F mask.

Exit code 0 only when every check passes; prints 100% PASS summary.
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
    raw = path.read_bytes()
    if raw.startswith(b"\xef\xbb\xbf"):
        raw = raw[3:]
    text = raw.decode("utf-8", errors="replace")
    return text.replace("\r\n", "\n").replace("\r", "\n")


def lex_powershell(src: str, keep_strings: bool = False) -> Tuple[str, List[Tuple[str, int]], List[str]]:
    """
    Lexer-aware processing of PowerShell source:
      - Blanks comments (line '#' and block '<# ... #>').
      - Handles here-strings (@'...'@ / @"..."@), single-quoted and double-quoted strings.
      - Collects bracket pairs only from executable code outside comments and strings.
      - If keep_strings is False, blanks string contents too (newlines preserved).
      - Returns (processed_text, brackets, errors).
    """
    out: List[str] = []
    brackets: List[Tuple[str, int]] = []
    errors: List[str] = []
    i = 0
    n = len(src)
    line = 1

    def append_literal(chunk: str) -> None:
        nonlocal line
        nl = chunk.count("\n")
        if keep_strings:
            out.append(chunk)
        elif nl:
            out.append("\n" * nl)
        line += nl

    while i < n:
        c = src[i]

        # Block comment <# ... #>
        if c == "<" and i + 1 < n and src[i + 1] == "#":
            start_line = line
            end = src.find("#>", i + 2)
            if end == -1:
                errors.append(f"unterminated block comment starting at line {start_line}")
                break
            append_literal(src[i : end + 2])
            i = end + 2
            continue

        # Line comment # ...
        if c == "#":
            while i < n and src[i] != "\n":
                i += 1
            continue

        # Here-string @' ... '@ or @" ... "@
        if (
            c == "@"
            and i + 1 < n
            and src[i + 1] in ("'", '"')
            and (i + 2 == n or src[i + 2] == "\n")
        ):
            quote = src[i + 1]
            start_line = line
            terminator = "\n" + quote + "@"
            pos = src.find(terminator, i + 2)
            if pos == -1:
                errors.append(f"unterminated here-string starting at line {start_line}")
                break
            end = pos + 3
            append_literal(src[i:end])
            i = end
            continue

        # Single-quoted string (PS doubles quotes)
        if c == "'":
            start = i
            start_line = line
            i += 1
            closed = False
            while i < n:
                if src[i] == "'":
                    if i + 1 < n and src[i + 1] == "'":
                        i += 2
                        continue
                    i += 1
                    closed = True
                    break
                i += 1
            if not closed:
                errors.append(f"unterminated single-quoted string at line {start_line}")
            append_literal(src[start:i])
            continue

        # Double-quoted string (backtick escapes, PS doubles quotes)
        if c == '"':
            start = i
            start_line = line
            i += 1
            closed = False
            while i < n:
                if src[i] == "`" and i + 1 < n:
                    i += 2
                    continue
                if src[i] == '"':
                    if i + 1 < n and src[i + 1] == '"':
                        i += 2
                        continue
                    i += 1
                    closed = True
                    break
                i += 1
            if not closed:
                errors.append(f"unterminated double-quoted string at line {start_line}")
            append_literal(src[start:i])
            continue

        if c == "\n":
            line += 1
            out.append(c)
            i += 1
            continue

        # Backtick line continuation / escape in bare code: skip escaped char
        if c == "`" and i + 1 < n:
            out.append(src[i : i + 2])
            if src[i + 1] == "\n":
                line += 1
            i += 2
            continue

        out.append(c)
        if c in "({[":
            brackets.append((c, line))
        elif c in ")}]":
            brackets.append((c, line))
        i += 1

    return "".join(out), brackets, errors


def check_bracket_balance(brackets: Iterable[Tuple[str, int]], pairs: dict) -> Tuple[bool, str]:
    stack: List[Tuple[str, int]] = []
    for ch, line in brackets:
        if ch in "({[":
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


def extract_function_body(src: str, name: str) -> str:
    """Extract text between `function <name> {` and its matching column-0 `}`."""
    m = re.search(r"(?m)^function\s+" + re.escape(name) + r"\s*\{", src)
    if not m:
        return ""
    start = m.end()
    end_m = re.search(r"(?m)^\}\s*$", src[start:])
    if not end_m:
        return ""
    return src[start : start + end_m.start()]


def find_all_function_names(code_only: str) -> List[str]:
    return re.findall(r"(?m)^function\s+([A-Za-z_][A-Za-z0-9_-]*)\s*\{", code_only)


def line_containing(text: str, needle: str) -> str:
    for ln in text.split("\n"):
        if needle in ln:
            return ln
    return ""


def check_common_ps1(chk: Checker, path: Path, required_switches: List[str]) -> Tuple[str, str, str]:
    """Returns (src, code_only, no_comments). Runs common hygiene checks; safe when file missing."""
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return "", "", ""

    raw = path.read_bytes()
    try:
        raw.decode("ascii")
        ascii_ok = True
        ascii_detail = ""
    except UnicodeDecodeError as exc:
        ascii_ok = False
        ascii_detail = f"non-ASCII byte at offset {exc.start}"
    chk.check(ascii_ok, f"{path.name}: pure ASCII source (PS 5.1 codepage-safe)", ascii_detail)
    chk.check(not raw.startswith(b"\xef\xbb\xbf"), f"{path.name}: no UTF-8 BOM")

    src = read_text(path)
    code_only, brackets, lex_errors = lex_powershell(src, keep_strings=False)
    no_comments, _, _ = lex_powershell(src, keep_strings=True)

    chk.check(len(lex_errors) == 0, f"{path.name}: no unterminated strings/comments/here-strings", "; ".join(lex_errors))
    ok, err = check_bracket_balance(brackets, {"{": "}", "(": ")", "[": "]"})
    chk.check(ok, f"{path.name}: balanced braces/parens/brackets (lexer-aware)", err)

    for pat, label in [
        (r"\?\?", "null-coalescing (??)"),
        (r"\?\.", "null-conditional (?.)"),
        (r"&&", "pipeline chain (&&)"),
        (r"\|\|", "pipeline chain (||)"),
    ]:
        chk.check(re.search(pat, code_only) is None, f"{path.name}: no PS7 {label}")
    q_count = code_only.count("?")
    chk.check(q_count == 0, f"{path.name}: no '?' operator in executable code", f"{q_count} found")

    for tok in ["-AsByteStream", "-Parallel", "-AsHashtable", "-SkipCertificateCheck", "ConvertFrom-Json -AsHashtable"]:
        chk.check(tok not in code_only, f"{path.name}: no PS7-only token {tok}")

    chk.check(
        re.search(r"\[CmdletBinding\(\)\]\s*param\s*\(", src) is not None,
        f"{path.name}: [CmdletBinding()] param(...) header",
    )
    chk.check("$ErrorActionPreference = 'Continue'" in src, f"{path.name}: $ErrorActionPreference = 'Continue' (native stderr safe)")

    for sw in required_switches:
        chk.check(re.search(r"\[switch\]\$" + re.escape(sw) + r"\b", src) is not None, f"{path.name}: [switch]${sw} parameter")

    funcs = find_all_function_names(code_only)
    chk.check(len(funcs) > 0, f"{path.name}: functions defined")
    dupes = sorted({f for f in funcs if funcs.count(f) > 1})
    chk.check(len(dupes) == 0, f"{path.name}: no duplicate function definitions", ", ".join(dupes))
    not_called = [f for f in funcs if len(re.findall(r"\b" + re.escape(f) + r"\b", code_only)) < 2]
    chk.check(len(not_called) == 0, f"{path.name}: every function is defined AND called (no dead helpers)", ", ".join(not_called))
    empty_bodies = [f for f in funcs if len(extract_function_body(src, f).strip()) == 0]
    chk.check(len(empty_bodies) == 0, f"{path.name}: every function body extracted (column-0 closing brace style)", ", ".join(empty_bodies))

    chk.check("$script:Counts" in code_only and "Add-Result" in code_only, f"{path.name}: Add-Result + $script:Counts result framework")
    chk.check("exit 1" in code_only and "exit 0" in code_only, f"{path.name}: exit 1 on failures / exit 0 on success")
    chk.check(re.search(r"(?m)^Invoke-Main\s*$", src) is not None, f"{path.name}: Invoke-Main invoked at end of script")
    return src, code_only, no_comments


def verify_optimize_modern_standby(chk: Checker, path: Path) -> None:
    print("")
    print("--- OptimizeModernStandby.ps1 ---")
    src, code_only, no_comments = check_common_ps1(chk, path, ["CheckOnly", "Apply", "Restore"])
    if not src:
        return

    # --- 1. CLI surface / mode handling ---
    for label, pat in {
        "BackupPath default C:\\ProgramData\\CaihongDailyPolish\\ModernStandby_backup.json": r"\[string\]\$BackupPath\s*=\s*'C:\\ProgramData\\CaihongDailyPolish\\ModernStandby_backup\.json'",
        "AcConnectivityStandby ValidateRange(0, 1) [int] = 1": r"\[ValidateRange\(\s*0\s*,\s*1\s*\)\]\s*\[int\]\$AcConnectivityStandby\s*=\s*1\b",
        "StandbyIdleAcSeconds ValidateRange(0, 86400) [int] = 300": r"\[ValidateRange\(\s*0\s*,\s*86400\s*\)\]\s*\[int\]\$StandbyIdleAcSeconds\s*=\s*300\b",
        "StandbyIdleDcSeconds ValidateRange(0, 86400) [int] = 120": r"\[ValidateRange\(\s*0\s*,\s*86400\s*\)\]\s*\[int\]\$StandbyIdleDcSeconds\s*=\s*120\b",
    }.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: param {label}")

    chk.check(
        "$script:OptAcConnectivityStandby = $AcConnectivityStandby" in src
        and "$script:OptStandbyIdleAcSeconds = $StandbyIdleAcSeconds" in src
        and "$script:OptStandbyIdleDcSeconds = $StandbyIdleDcSeconds" in src,
        f"{path.name}: param values wired into $script:Opt* variables",
    )
    chk.check(
        "$script:ModeConflict = " in src
        and "if ($script:ModeConflict) {" in code_only
        and "exit 2" in code_only,
        f"{path.name}: -CheckOnly / -Apply / -Restore mutually exclusive + exit 2",
    )
    chk.check(
        "if ((-not $script:ModeCheckOnly) -and (-not $script:ModeApply) -and (-not $script:ModeRestore)) {" in src
        and "$script:ModeCheckOnly = $true" in src,
        f"{path.name}: default mode is CheckOnly (read-only audit)",
    )
    chk.check("$script:BackupPath = $BackupPath" in src, f"{path.name}: $script:BackupPath wired from -BackupPath")

    # --- 2. Admin check for write modes ---
    admin_body = extract_function_body(src, "Test-IsAdministrator")
    chk.check(
        "IsInRole" in admin_body and "Administrator" in admin_body,
        f"{path.name}: Test-IsAdministrator uses WindowsPrincipal.IsInRole(Administrator)",
    )
    apply_body = extract_function_body(src, "Invoke-StandbyApply")
    restore_body = extract_function_body(src, "Invoke-StandbyRestore")
    chk.check("if (-not (Test-IsAdministrator)) {" in apply_body, f"{path.name}: -Apply requires Administrator (Test-IsAdministrator gate)")
    chk.check("if (-not (Test-IsAdministrator)) {" in restore_body, f"{path.name}: -Restore requires Administrator (Test-IsAdministrator gate)")

    # --- 3. Standard power setting GUIDs / aliases ---
    power_ids = [
        "fea3413e-7e05-4911-9a71-700331f1c294",
        "f15576e8-98b7-4186-b944-eafa664402d9",
        "238c9fa8-0aad-41ed-83f4-97be242c8f20",
        "bd3b718a-0680-4d9d-8ab2-e1d2b4ac806d",
        "29f6c1db-86da-48c5-9fdb-f2b67b1f44da",
        "9d7815a6-7ee4-497e-8888-515a05f02364",
        "4f971e89-eebd-4455-a8de-9e59040e7347",
        "5ca83367-6e45-459f-a27b-476b1d01c936",
    ]
    missing_ids = [g for g in power_ids if g not in src]
    chk.check(len(missing_ids) == 0, f"{path.name}: all 8 standard power setting GUIDs present", ", ".join(missing_ids))
    aliases = ["SUB_NONE", "CONNECTIVITYINSTANDBY", "SUB_SLEEP", "RTCWAKE", "STANDBYIDLE", "HIBERNATEIDLE", "SUB_BUTTONS", "LIDACTION"]
    missing_alias = [a for a in aliases if ("'" + a + "'") not in src]
    chk.check(len(missing_alias) == 0, f"{path.name}: all 8 power setting aliases present", ", ".join(missing_alias))
    chk.check(
        "$script:SubNoneGuid = 'fea3413e-7e05-4911-9a71-700331f1c294'" in src
        and "$script:ConnectivityStandbyGuid = 'f15576e8-98b7-4186-b944-eafa664402d9'" in src
        and "$script:RtcWakeGuid = 'bd3b718a-0680-4d9d-8ab2-e1d2b4ac806d'" in src
        and "$script:LidActionGuid = '5ca83367-6e45-459f-a27b-476b1d01c936'" in src,
        f"{path.name}: GUID constants mapped to correct aliases",
    )

    # --- 4. Audit commands: powercfg /a, /requests, /devicequery wake_armed, /sleepstudy /xml /duration 3 ---
    audit_needles = [
        "'powercfg'",
        "'/a'",
        "'/requests'",
        "'/devicequery'",
        "'wake_armed'",
        "'/sleepstudy'",
        "'/xml'",
        "'/duration'",
        "'/output'",
        "'3'",
    ]
    missing_audit = [n for n in audit_needles if n not in src]
    chk.check(len(missing_audit) == 0, f"{path.name}: powercfg audit command tokens present (/a, /requests, /devicequery wake_armed, /sleepstudy /xml /duration 3)", ", ".join(missing_audit))
    chk.check("S0\\s+Low\\s+Power\\s+Idle" in src, f"{path.name}: confirms 'S0 Low Power Idle' from powercfg /a")
    chk.check(
        "Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/a')" in src
        and "Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/requests')" in src
        and "Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/devicequery', 'wake_armed')" in src
        and "Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/sleepstudy', '/output', $tempXml, '/xml', '/duration', '3')" in src,
        f"{path.name}: exact powercfg invocations for /a, /requests, /devicequery wake_armed, /sleepstudy /output <tmp> /xml /duration 3",
    )

    # --- 5. SleepStudy XML parsing / TopOffender / drain rate ---
    sleep_body = extract_function_body(src, "Invoke-SleepStudySection")
    off_body = extract_function_body(src, "Get-TopOffenderRows")
    chk.check("$doc.Load($tempXml)" in sleep_body, f"{path.name}: SleepStudy XML loaded from powercfg /output temp file")
    chk.check("GetTempPath" in sleep_body and "Remove-Item -LiteralPath $tempXml -Force" in sleep_body, f"{path.name}: temp SleepStudy XML cleaned up after parsing")
    chk.check("mWh/h" in sleep_body and "%/h" in sleep_body, f"{path.name}: reports overnight drain rate in mWh/h and %/h")
    chk.check("mWh/h" in src and "%/h" in src, f"{path.name}: mWh/h and %/h units present in source")
    chk.check("ScenarioInstance" in src and "TopOffender" in src, f"{path.name}: parses ScenarioInstance / TopOffender nodes")
    chk.check("LocalName" in code_only, f"{path.name}: namespace-agnostic XML parsing via LocalName")
    chk.check(
        "Find-XmlNodesByLocalName -Node $Root -LocalName 'ScenarioInstance'" in off_body
        and "Find-XmlNodesByLocalName -Node $inst -LocalName 'TopOffender'" in off_body,
        f"{path.name}: Get-TopOffenderRows walks ScenarioInstance -> descendant TopOffender",
    )
    chk.check(
        "$script:DrainWarnPercentPerHour = 2.0" in src and "$script:DrainWarnMWhPerHour = 300.0" in src,
        f"{path.name}: overnight drain thresholds defined (2.0 %/h, 300 mWh/h)",
    )
    chk.check(
        "Session" in sleep_body and "Sort-Object" in sleep_body and "[Math]::Min(10" in sleep_body,
        f"{path.name}: SleepStudy session summary + top-10 offender ranking",
    )
    chk.check(
        "$script:DrainWarnPercentPerHour" in sleep_body and "$script:DrainWarnMWhPerHour" in sleep_body and "Add-Result 'WARN'" in sleep_body and "Add-Result 'PASS'" in sleep_body,
        f"{path.name}: drain rate compared to thresholds with PASS/WARN",
    )
    dur_body = extract_function_body(src, "ConvertTo-DurationHoursOrNull")
    chk.check(
        "* 24.0" in dur_body and "/ 60.0" in dur_body and "/ 3600.0" in dur_body,
        f"{path.name}: duration parser handles ISO-8601 / hh:mm:ss / h:mm / unit-suffixed / seconds",
    )
    fmt_body = extract_function_body(src, "Format-Num")
    chk.check("InvariantCulture" in fmt_body, f"{path.name}: numeric formatting uses InvariantCulture")
    act_body = extract_function_body(src, "Get-ActivePowerScheme")
    chk.check("'/getactivescheme'" in act_body, f"{path.name}: active power scheme recorded via powercfg /getactivescheme")

    # --- 6. Power setting specs ---
    specs_body = extract_function_body(src, "Get-PowerSettingSpecs")
    for sid in ["ConnectivityInStandby", "RtcWake", "LidAction", "StandbyIdle", "HibernateIdle"]:
        chk.check(("Id = '" + sid + "'") in specs_body, f"{path.name}: power spec {sid} present")
    conn_line = line_containing(specs_body, "Id = 'ConnectivityInStandby'")
    chk.check(
        "TargetAc = $script:OptAcConnectivityStandby" in conn_line and "TargetDc = 0" in conn_line,
        f"{path.name}: ConnectivityInStandby DC=0 (no network wake on battery), AC configurable via $script:OptAcConnectivityStandby",
    )
    chk.check(
        "TargetAc = $script:OptAcConnectivityStandby; TargetDc = 0" in conn_line,
        f"{path.name}: ConnectivityInStandby spec exact target wiring",
    )
    rtc_line = line_containing(specs_body, "Id = 'RtcWake'")
    chk.check("TargetAc = 0; TargetDc = 0" in rtc_line, f"{path.name}: RTCWAKE (wake timers) AC=0 DC=0")
    lid_line = line_containing(specs_body, "Id = 'LidAction'")
    chk.check("TargetAc = 1; TargetDc = 1" in lid_line, f"{path.name}: LIDACTION = 1 (Sleep) on AC and DC")
    std_line = line_containing(specs_body, "Id = 'StandbyIdle'")
    chk.check(
        "TargetAc = $script:OptStandbyIdleAcSeconds" in std_line and "TargetDc = $script:OptStandbyIdleDcSeconds" in std_line,
        f"{path.name}: STANDBYIDLE targets configurable ($script:OptStandbyIdleAcSeconds / $script:OptStandbyIdleDcSeconds)",
    )
    hib_line = line_containing(specs_body, "Id = 'HibernateIdle'")
    chk.check("TargetAc = 0; TargetDc = 0" in hib_line, f"{path.name}: HIBERNATEIDLE = 0/0 (never enables doze-to-hibernate)")
    chk.check(
        "$script:SubNoneGuid = 'fea3413e-7e05-4911-9a71-700331f1c294'" in src
        and "SubGroupGuid = $script:SubNoneGuid" in conn_line
        and "SettingGuid = $script:ConnectivityStandbyGuid" in conn_line,
        f"{path.name}: ConnectivityInStandby mapped to SUB_NONE / CONNECTIVITYINSTANDBY GUIDs",
    )
    chk.check(
        "SubGroupGuid = $script:SubSleepGuid" in rtc_line
        and "SettingGuid = $script:RtcWakeGuid" in rtc_line
        and "SubGroupGuid = $script:SubButtonsGuid" in lid_line
        and "SettingGuid = $script:LidActionGuid" in lid_line
        and "SubGroupGuid = $script:SubSleepGuid" in std_line
        and "SettingGuid = $script:StandbyIdleGuid" in std_line
        and "SettingGuid = $script:HibernateIdleGuid" in hib_line,
        f"{path.name}: power specs mapped to SUB_SLEEP / SUB_BUTTONS GUIDs",
    )

    # --- 7. Power setting read/write helpers ---
    pair_body = extract_function_body(src, "Get-PowerSettingPair")
    chk.check(
        "Invoke-NativeCommand -FilePath 'powercfg' -Arguments @('/query', 'SCHEME_CURRENT', $SubGroupGuid, $SettingGuid)" in pair_body,
        f"{path.name}: Get-PowerSettingPair runs powercfg /query SCHEME_CURRENT <subGuid> <setGuid>",
    )
    chk.check(
        "Current AC Power Setting Index" in pair_body and "Current DC Power Setting Index" in pair_body,
        f"{path.name}: parses English 'Current AC/DC Power Setting Index' lines",
    )
    chk.check(
        "0x([0-9a-fA-F]{1,8})" in pair_body and "$hex[$hex.Count - 2]" in pair_body and "$hex[$hex.Count - 1]" in pair_body,
        f"{path.name}: localized fallback parses last two 0x values",
    )
    setp_body = extract_function_body(src, "Set-PowerSettingValue")
    chk.check(
        "& powercfg /setacvalueindex SCHEME_CURRENT $SubGroupGuid $SettingGuid $Value" in setp_body
        and "& powercfg /setdcvalueindex SCHEME_CURRENT $SubGroupGuid $SettingGuid $Value" in setp_body,
        f"{path.name}: Set-PowerSettingValue uses powercfg /setacvalueindex and /setdcvalueindex",
    )
    chk.check(
        "ValidateSet('AC', 'DC')" in setp_body and "throw" in setp_body,
        f"{path.name}: Set-PowerSettingValue validates scope and throws on non-zero exit code",
    )
    sync_body = extract_function_body(src, "Sync-ActivePowerScheme")
    chk.check("& powercfg /setactive SCHEME_CURRENT" in sync_body, f"{path.name}: Sync-ActivePowerScheme runs powercfg /setactive SCHEME_CURRENT")

    # --- 8. Registry targets ---
    chk.check(
        "$script:MaintenanceKey = 'HKLM:\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\Maintenance'" in src
        and "$script:MaintenanceWakeName = 'WakeUp'" in src,
        f"{path.name}: Automatic Maintenance WakeUp key path + value name",
    )
    reg_body = extract_function_body(src, "Get-RegistryTargetSpecs")
    maint_line = line_containing(reg_body, "Role = 'MaintenanceWakeUp'")
    chk.check(
        "$script:MaintenanceKey" in maint_line and "$script:MaintenanceWakeName" in maint_line
        and "DesiredKind = 'DWord'" in maint_line and "DesiredValue = 0" in maint_line,
        f"{path.name}: Maintenance WakeUp target = DWORD 0",
    )
    chk.check(
        "'*WakeOnMagicPacket'" in reg_body and "'*WakeOnPattern'" in reg_body and "'wowEnable'" in reg_body,
        f"{path.name}: WCN7850 WoWLAN registry targets *WakeOnMagicPacket / *WakeOnPattern / wowEnable present",
    )
    womp_line = line_containing(reg_body, "'*WakeOnMagicPacket'")
    wop_line = line_containing(reg_body, "'*WakeOnPattern'")
    wow_line = line_containing(reg_body, "'wowEnable'")
    chk.check(
        "DesiredKind = 'String'" in womp_line and "DesiredValue = '0'" in womp_line,
        f"{path.name}: *WakeOnMagicPacket target = String '0'",
    )
    chk.check(
        "DesiredKind = 'String'" in wop_line and "DesiredValue = '0'" in wop_line,
        f"{path.name}: *WakeOnPattern target = String '0'",
    )
    chk.check(
        "DesiredKind = 'DWord'" in wow_line and "DesiredValue = 0" in wow_line,
        f"{path.name}: wowEnable target = DWORD 0",
    )
    chk.check(
        "foreach ($nic in @(Get-Wcn7850ClassKeys))" in reg_body and "$nic.Path" in reg_body,
        f"{path.name}: WCN7850 registry targets applied per detected NIC class key",
    )
    chk.check(
        "$script:NetClassKey = 'HKLM:\\SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}'" in src,
        f"{path.name}: network class key exact (HKLM\\SYSTEM\\CurrentControlSet\\Control\\Class\\{{4d36e972-e325-11ce-bfc1-08002be10318}})",
    )
    chk.check(
        "$script:PowerControlKey = 'HKLM:\\SYSTEM\\CurrentControlSet\\Control\\Power'" in src,
        f"{path.name}: $script:PowerControlKey (read-only HibernateEnabled observer) present",
    )
    wcn_body = extract_function_body(src, "Get-Wcn7850ClassKeys")
    chk.check("ven_17cb*dev_1107" in wcn_body, f"{path.name}: WCN7850 detection via PCI ven_17cb*dev_1107")
    chk.check("FastConnect*7800" in wcn_body, f"{path.name}: WCN7850 detection via FastConnect*7800 description")
    chk.check("'qcwlan'" in wcn_body or "qcwlan" in wcn_body, f"{path.name}: WCN7850 detection via Ndi Service = qcwlan")
    chk.check("^\\d{4}$" in wcn_body or "\\d{4}" in wcn_body, f"{path.name}: WCN7850 class enumeration filters numeric class subkeys")
    chk.check(
        "Get-NetAdapter -IncludeHidden" in apply_body and "InterfaceDescription -like '*FastConnect*7800*'" in apply_body
        and "Set-NetAdapterPowerManagement -Name $nic.Name -WakeOnMagicPacket Disabled -WakeOnPattern Disabled -NoRestart" in apply_body,
        f"{path.name}: -Apply disables WoWLAN via Set-NetAdapterPowerManagement -WakeOnMagicPacket Disabled -WakeOnPattern Disabled -NoRestart",
    )
    chk.check(
        "if ($nics.Count -eq 0) {" in apply_body,
        f"{path.name}: -Apply handles absent FastConnect 7800 NetAdapter gracefully (INFO)",
    )

    # --- 9. WCN7850 PCIe ASPM opt-out guard read-only ---
    chk.check(
        "$script:WcnPciBase = 'HKLM:\\SYSTEM\\CurrentControlSet\\Enum\\PCI'" in src,
        f"{path.name}: ASPM guard scans Enum\\PCI (read-only)",
    )
    chk.check(
        "$script:WcnPciParamsGuid = 'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'" in src,
        f"{path.name}: ASPM guard Device Parameters GUID e5b3b5ac-9725-4f78-963f-03dfb1d828c7",
    )
    guard_body = extract_function_body(src, "Get-Wcn7850AspmGuardSnapshot")
    chk.check(
        "VEN_17CB&DEV_1107" in guard_body and "$script:WcnPciBase" in guard_body and "$script:WcnPciParamsGuid" in guard_body,
        f"{path.name}: ASPM guard snapshots VEN_17CB&DEV_1107 instances under Device Parameters\\{{guid}}",
    )
    chk.check(
        "'ASPMOptIn', 'ASPMOptOut', 'D3ColdSupported', 'RecoveryDisabled'" in guard_body,
        f"{path.name}: ASPM guard records ASPMOptIn / ASPMOptOut / D3ColdSupported / RecoveryDisabled",
    )
    chk.check(
        not re.search(r"\b(New-ItemProperty|Set-ItemProperty|Remove-ItemProperty|New-Item|Set-Item|Remove-Item)\b", guard_body),
        f"{path.name}: Get-Wcn7850AspmGuardSnapshot performs ZERO writes (read-only)",
    )
    write_cmd_re = re.compile(r"\b(New-ItemProperty|Set-ItemProperty|Remove-ItemProperty|New-Item|Set-Item|Remove-Item)\b")
    write_cmd_lines = [ln for ln in src.split("\n") if write_cmd_re.search(ln)]
    aspm_write_lines = [
        ln.strip() for ln in write_cmd_lines
        if re.search(r"ASPM|WcnPci|Wcn7850Aspm|Enum\\PCI|Wcn7850Pcie|ASPMOpt", ln, re.IGNORECASE)
    ]
    chk.check(len(aspm_write_lines) == 0, f"{path.name}: NO write cmdlet line touches ASPM / Enum\\PCI / WCN7850 guard keys", "; ".join(aspm_write_lines))
    setter_bodies = (
        extract_function_body(src, "Set-RegistryDwordValue")
        + extract_function_body(src, "Set-RegistryStringValue")
        + extract_function_body(src, "Set-RegistryValueFromSnapshot")
    )
    chk.check(
        not re.search(r"ASPM|WcnPci|Wcn7850Aspm|Enum\\PCI", setter_bodies, re.IGNORECASE),
        f"{path.name}: registry setter functions never reference ASPM guard paths",
    )
    chk.check(
        "Compare-AspmGuardSnapshots -Before $guardBefore -After $guardAfter" in apply_body
        and "WCN7850 PCIe ASPM opt-out guard unchanged (read-only check before/after Apply)" in apply_body,
        f"{path.name}: -Apply compares ASPM guard before/after and fails on any change",
    )
    chk.check(
        "Get-Wcn7850AspmGuardSnapshot" in extract_function_body(src, "Invoke-RegistryTargetAudit")
        and "NEVER modified by this script" in src,
        f"{path.name}: audit reports ASPM guard read-only and never modified",
    )

    # --- 10. Backup / restore completeness ---
    backup_body = extract_function_body(src, "New-ModernStandbyBackup")
    chk.check(
        "SchemaVersion = $script:BackupSchemaVersion" in backup_body
        and "Tool = 'OptimizeModernStandby.ps1'" in backup_body
        and "CreatedUtc = $now" in backup_body
        and "ActiveSchemeGuid = [string]$scheme.Guid" in backup_body
        and "HibernateEnabledObserved = (Get-HibernateEnabledObserved)" in backup_body,
        f"{path.name}: backup JSON metadata (schema, tool, timestamps, active scheme, hibernate observed)",
    )
    chk.check(
        "PowerSettings = @($powerRows)" in backup_body
        and "Registry = @($regRows)" in backup_body
        and "ProtectedServicesObserved = @($protectedRows)" in backup_body
        and "WcnAspmGuardObserved = @(Get-Wcn7850AspmGuardSnapshot)" in backup_body
        and "Wcn7850Adapters = @($adapters)" in backup_body,
        f"{path.name}: backup captures PowerSettings, Registry, WcnAspmGuardObserved, Wcn7850Adapters, ProtectedServicesObserved",
    )
    chk.check(
        "AppliedConfig = [PSCustomObject]@{" in backup_body
        and "AcConnectivityStandby = $script:OptAcConnectivityStandby" in backup_body
        and "StandbyIdleAcSeconds = $script:OptStandbyIdleAcSeconds" in backup_body
        and "StandbyIdleDcSeconds = $script:OptStandbyIdleDcSeconds" in backup_body,
        f"{path.name}: backup records AppliedConfig (AC connectivity toggle + idle targets)",
    )
    chk.check(
        "SubGroupAlias = [string]$spec.SubGroupAlias" in backup_body
        and "SubGroupGuid = [string]$spec.SubGroupGuid" in backup_body
        and "SettingAlias = [string]$spec.SettingAlias" in backup_body
        and "SettingGuid = [string]$spec.SettingGuid" in backup_body
        and "Ac = $pair.Ac" in backup_body
        and "Dc = $pair.Dc" in backup_body
        and "ReadOk = [bool]$pair.Found" in backup_body,
        f"{path.name}: each PowerSettings row keeps aliases, GUIDs, original AC/DC values and read status",
    )
    chk.check(
        "Exists = [bool]$snap.Exists" in backup_body
        and "Kind = [string]$snap.Kind" in backup_body
        and "Value = $snap.Value" in backup_body
        and "Role = [string]$t.Role" in backup_body
        and "Path = [string]$t.Path" in backup_body
        and "Name = [string]$t.Name" in backup_body,
        f"{path.name}: each Registry row keeps Role, Label, Path, Name, Exists, Kind, original Value + DesiredKind/DesiredValue",
    )
    chk.check(
        "DesiredKind = [string]$t.DesiredKind" in backup_body and "DesiredValue = $t.DesiredValue" in backup_body,
        f"{path.name}: each Registry row keeps DesiredKind/DesiredValue",
    )
    snap_body = extract_function_body(src, "Get-RegistryValueSnapshot")
    chk.check(
        "Exists = $false" in snap_body and "Kind = ''" in snap_body and "Value = $null" in snap_body,
        f"{path.name}: Get-RegistryValueSnapshot initializes Exists=false / Kind='' / Value=null",
    )
    chk.check(
        "GetValueKind($Name)" in snap_body
        and "DoNotExpandEnvironmentNames" in snap_body
        and "$snap.Exists = $true" in snap_body
        and "$snap.Kind = $kindText" in snap_body
        and "$snap.Value = $raw" in snap_body,
        f"{path.name}: Get-RegistryValueSnapshot records Exists / Kind (GetValueKind) / Value (unexpanded)",
    )
    save_body = extract_function_body(src, "Save-BackupFile")
    chk.check(
        "ConvertTo-Json -Depth 10" in save_body
        and "WriteAllText($Path, $json, $enc)" in save_body
        and "UTF8Encoding($false)" in save_body
        and "New-Item -Path $dir -ItemType Directory -Force" in save_body,
        f"{path.name}: Save-BackupFile writes UTF-8 (no BOM) JSON depth 10, creating parent dir",
    )
    chk.check("ConvertFrom-Json" in extract_function_body(src, "Read-BackupFile"), f"{path.name}: Read-BackupFile parses JSON backup")

    # backup BEFORE any modification
    save_idx = apply_body.find("Save-BackupFile")
    first_set_power = apply_body.find("Set-PowerSettingValue")
    first_set_reg_dw = apply_body.find("Set-RegistryDwordValue")
    first_set_reg_str = apply_body.find("Set-RegistryStringValue")
    first_net_adapter = apply_body.find("Set-NetAdapterPowerManagement")
    new_backup_idx = apply_body.find("New-ModernStandbyBackup")
    chk.check(
        save_idx != -1 and first_set_power != -1 and first_set_reg_dw != -1 and first_set_reg_str != -1 and first_net_adapter != -1,
        f"{path.name}: Apply body contains Save-BackupFile + power/registry/NIC writes",
    )
    chk.check(
        save_idx != -1 and first_set_power != -1 and save_idx < first_set_power
        and save_idx < first_set_reg_dw and save_idx < first_set_reg_str and save_idx < first_net_adapter,
        f"{path.name}: Save-BackupFile happens BEFORE first Set-PowerSettingValue / Set-RegistryDwordValue / Set-RegistryStringValue / Set-NetAdapterPowerManagement",
    )
    fresh_save_idx = apply_body.find("Save-BackupFile -Path $script:BackupPath -Data $backup", new_backup_idx) if new_backup_idx != -1 else -1
    chk.check(
        new_backup_idx != -1 and fresh_save_idx != -1 and new_backup_idx < fresh_save_idx and fresh_save_idx < first_set_power,
        f"{path.name}: fresh backup snapshot -> Save-BackupFile -> only then modifications",
    )
    chk.check(
        "if (-not (Save-BackupFile -Path $script:BackupPath -Data $backup)) {" in apply_body
        and "no changes were made" in apply_body,
        f"{path.name}: Apply aborts before any change if backup could not be written",
    )
    # existing backup preserved + corrupt backup refused
    chk.check(
        "$backupFileExists = Test-Path -LiteralPath $script:BackupPath" in apply_body
        and "if ($backupFileExists) {" in apply_body,
        f"{path.name}: Apply checks for an existing backup file before snapshotting",
    )
    chk.check(
        "if ($null -eq $existing) {" in apply_body and "refusing to overwrite" in apply_body.lower(),
        f"{path.name}: corrupt/unreadable existing backup refuses to overwrite",
    )
    corrupt_block = apply_body[apply_body.find("if ($null -eq $existing) {") : apply_body.find("$backup = $existing")]
    chk.check("return" in corrupt_block, f"{path.name}: corrupt backup branch returns without modifying anything")
    existing_block_start = apply_body.find("if ($backupFileExists) {")
    existing_block_end = apply_body.find("} else {", existing_block_start)
    existing_block = apply_body[existing_block_start:existing_block_end] if existing_block_start != -1 else ""
    chk.check(
        "$backup = $existing" in existing_block
        and "LastAppliedUtc" in existing_block
        and "LastAppliedConfig" in existing_block
        and "New-ModernStandbyBackup" not in existing_block,
        f"{path.name}: existing backup preserved (original pre-apply snapshot reused, only LastAppliedUtc/LastAppliedConfig refreshed)",
    )
    chk.check(
        "Existing backup preserved (original pre-apply snapshot kept)" in apply_body,
        f"{path.name}: Apply logs that existing backup was preserved",
    )

    # Restore completeness
    chk.check(
        "Set-PowerSettingValue -Scope 'AC' -SubGroupGuid $subGuid -SettingGuid $setGuid -Value ([int]$row.Ac)" in restore_body
        and "Set-PowerSettingValue -Scope 'DC' -SubGroupGuid $subGuid -SettingGuid $setGuid -Value ([int]$row.Dc)" in restore_body
        and "if ($null -ne $row.Ac) {" in restore_body
        and "if ($null -ne $row.Dc) {" in restore_body,
        f"{path.name}: Restore writes back every recorded AC/DC power setting from backup",
    )
    chk.check(
        "Sync-ActivePowerScheme" in restore_body,
        f"{path.name}: Restore re-activates the power scheme (powercfg /setactive SCHEME_CURRENT)",
    )
    chk.check(
        "Set-RegistryValueFromSnapshot -Snapshot $snap" in restore_body
        and "Exists = [bool]$row.Exists" in restore_body
        and "Kind = [string]$row.Kind" in restore_body,
        f"{path.name}: Restore replays every Registry snapshot row",
    )
    chk.check(
        "Removed registry value created by Apply" in restore_body,
        f"{path.name}: Restore removes registry values that did not exist before Apply",
    )
    chk.check(
        "Get-NetAdapter -IncludeHidden" in restore_body
        and "Set-NetAdapterPowerManagement -Name $nic.Name -WakeOnMagicPacket $wompMode -WakeOnPattern $wopMode -NoRestart" in restore_body
        and "$restoreWomp = $true" in restore_body and "$restoreWop = $true" in restore_body,
        f"{path.name}: Restore re-enables WoWLAN on NIC when backup had non-zero *WakeOnMagicPacket / *WakeOnPattern",
    )
    chk.check(
        "Get-PowerSettingPair" in restore_body and "Test-RegistryValueMatchesDesired" in restore_body
        and "Add-Result 'PASS' ('Verify restored ' + [string]$row.Id" in restore_body
        and "Add-Result 'PASS' ('Verify restored registry ' + [string]$row.Path" in restore_body
        and "Add-Result 'FAIL' ('Verify restore power setting '" in restore_body
        and "Add-Result 'FAIL' ('Verify restored registry '" in restore_body,
        f"{path.name}: Restore verifies every power setting and registry value after restoring (PASS/FAIL per row)",
    )
    chk.check("Backup kept at:" in restore_body, f"{path.name}: Restore keeps the backup file for future re-apply/restore")
    snap_restore_body = extract_function_body(src, "Set-RegistryValueFromSnapshot")
    chk.check(
        "Remove-ItemProperty -LiteralPath $path -Name $name" in snap_restore_body
        and "if ([bool]$Snapshot.Exists) {" in snap_restore_body,
        f"{path.name}: Set-RegistryValueFromSnapshot removes the value when Exists=false",
    )
    for kind, ptype in [("DWord", "DWord"), ("QWord", "QWord"), ("ExpandString", "ExpandString"), ("MultiString", "MultiString")]:
        chk.check(
            ("$kind -eq '" + kind + "'") in snap_restore_body and ("-PropertyType " + ptype) in snap_restore_body,
            f"{path.name}: Set-RegistryValueFromSnapshot restores {kind} values as {ptype}",
        )
    chk.check(
        "-PropertyType String -Value ([string]$Snapshot.Value)" in snap_restore_body,
        f"{path.name}: Set-RegistryValueFromSnapshot restores String (default branch) values",
    )
    chk.check(
        "New-Item -Path $path -Force" in snap_restore_body,
        f"{path.name}: Set-RegistryValueFromSnapshot recreates missing registry key before restore (needed when value existed only after Apply)",
    )

    # --- 11. NEVER enable hibernate ---
    chk.check(re.search(r"powercfg\s+/h\b", code_only) is None, f"{path.name}: no 'powercfg /h' invocation anywhere in executable code")
    chk.check("/h" not in code_only, f"{path.name}: no '/h' switch token in executable code (hibernate never turned on)")
    raw_h_lines = [ln.strip() for ln in src.split("\n") if re.search(r"powercfg\s+/h\b", ln, re.IGNORECASE)]
    bad_h_lines = [ln for ln in raw_h_lines if ("&" in ln) or ("-FilePath" in ln) or ("Arguments" in ln) or ("Start-Process" in ln) or ("Invoke-NativeCommand" in ln)]
    chk.check(
        len(bad_h_lines) == 0,
        f"{path.name}: raw lines mentioning 'powercfg /h' contain no invocation tokens (documentation only, never executed)",
        "; ".join(bad_h_lines),
    )
    hib_writes = [ln.strip() for ln in write_cmd_lines if "HibernateEnabled" in ln]
    chk.check(len(hib_writes) == 0, f"{path.name}: NO write cmdlet line touches HibernateEnabled", "; ".join(hib_writes))
    chk.check(
        "$script:PowerControlKey" not in setter_bodies
        and "HibernateEnabled" not in setter_bodies,
        f"{path.name}: registry setter functions never touch HibernateEnabled",
    )
    hib_obs_body = extract_function_body(src, "Get-HibernateEnabledObserved")
    chk.check(
        "Get-RegistryValueSnapshot -Path $script:PowerControlKey -Name 'HibernateEnabled'" in hib_obs_body
        and not re.search(r"\b(New-ItemProperty|Set-ItemProperty|Remove-ItemProperty|New-Item|Set-Item|Remove-Item)\b", hib_obs_body),
        f"{path.name}: HibernateEnabled is only READ via Get-RegistryValueSnapshot (never written)",
    )
    chk.check(
        "TargetAc = 0; TargetDc = 0" in hib_line and "'Hibernate idle timeout (doze-to-hibernate disabled)'" in specs_body,
        f"{path.name}: HIBERNATEIDLE target 0/0 clearly documented as disabled",
    )
    chk.check(
        "never enables hibernate" in src.lower() or "never changed or enabled hibernate" in src.lower(),
        f"{path.name}: header/runtime explicitly documents hibernate is never enabled",
    )
    chk.check(
        re.search(r"New-ItemProperty[^\n]*HibernateEnabled", src) is None
        and re.search(r"Set-ItemProperty[^\n]*HibernateEnabled", src) is None,
        f"{path.name}: no registry write pattern against HibernateEnabled in raw source",
    )

    # --- 12. Protected services (NEVER disabled / stopped / reconfigured) ---
    chk.check(
        "$script:ProtectedServices = @('DisplayEnhancementService', 'SensrSvc', 'SensorService', 'CaihongPogo')" in src,
        f"{path.name}: $script:ProtectedServices exact list (DisplayEnhancementService, SensrSvc, SensorService, CaihongPogo)",
    )
    forbidden_svc = [
        (r"\bSet-Service\b", "Set-Service"),
        (r"\bStop-Service\b", "Stop-Service"),
        (r"\bStart-Service\b", "Start-Service"),
        (r"\bRestart-Service\b", "Restart-Service"),
        (r"\bNew-Service\b", "New-Service"),
        (r"\bsuspend-service\b", "Suspend-Service"),
        (r"\bsc\.exe\b", "sc.exe"),
        (r"\bsc\s+config\b", "sc config"),
        (r"\bsc\s+stop\b", "sc stop"),
        (r"\bsc\s+start\b", "sc start"),
        (r"\bsc\s+delete\b", "sc delete"),
    ]
    for pat, label in forbidden_svc:
        chk.check(re.search(pat, code_only, re.IGNORECASE) is None, f"{path.name}: zero '{label}' usage in executable code (protected services untouched)")
    protected_names = ["DisplayEnhancementService", "SensrSvc", "SensorService", "CaihongPogo"]
    leaked = [n for n in protected_names if re.search(n, code_only, re.IGNORECASE) is not None]
    chk.check(len(leaked) == 0, f"{path.name}: protected service names appear only as string data (never in executable code paths)", ", ".join(leaked))
    chk.check(
        "foreach ($svcName in @($script:ProtectedServices))" in backup_body
        and "State = [string]$st.State" in backup_body and "StartMode = [string]$st.StartMode" in backup_body,
        f"{path.name}: protected services snapshot records read-only State/StartMode",
    )
    prot_audit_body = extract_function_body(src, "Invoke-ProtectedServicesAudit")
    chk.check(
        "Protected services are audited read-only; this script NEVER disables, stops or reconfigures them." in prot_audit_body
        and "(never modified by this script)" in prot_audit_body,
        f"{path.name}: protected services audit message states never modified by this script",
    )
    chk.check(
        "Protected services unchanged: DisplayEnhancementService, SensrSvc, SensorService, CaihongPogo were NEVER disabled, stopped or reconfigured." in apply_body,
        f"{path.name}: Apply verifies protected services are unchanged after applying",
    )

    # --- 13. Framework / dispatch ---
    main_body = extract_function_body(src, "Invoke-Main")
    chk.check(
        "Invoke-StandbyApply" in main_body and "Invoke-StandbyRestore" in main_body and "Invoke-StandbyAudit" in main_body,
        f"{path.name}: Invoke-Main dispatches Apply / Restore / Audit",
    )
    chk.check(
        "if ($script:ModeApply) {" in main_body and "} elseif ($script:ModeRestore) {" in main_body and "} else {" in main_body,
        f"{path.name}: mode dispatch defaults to read-only audit",
    )
    chk.check(
        "[int]$script:Counts['FAIL'] -gt 0" in main_body and "exit 1" in main_body and "exit 0" in main_body,
        f"{path.name}: exit code reflects FAIL count (1 on failures, 0 otherwise)",
    )
    chk.check(
        "PASS=" in main_body and "WARN=" in main_body and "FAIL=" in main_body and "INFO=" in main_body,
        f"{path.name}: summary prints PASS/WARN/FAIL/INFO counts",
    )
    chk.check(
        "Invoke-StandbyAudit" in code_only and "Invoke-PowerSettingAudit" in code_only and "Invoke-RegistryTargetAudit" in code_only and "Invoke-ProtectedServicesAudit" in code_only,
        f"{path.name}: audit pulls together power settings, registry targets and protected services",
    )
    chk.check(
        "Add-Result 'FAIL'" in apply_body and "Add-Result 'PASS'" in apply_body,
        f"{path.name}: Apply reports PASS/FAIL verification results",
    )
    chk.check(
        "Read-BackupFile" in restore_body and "if ($null -eq $backup) {" in restore_body and "Backup file not found" in restore_body,
        f"{path.name}: Restore fails cleanly when backup missing or corrupt",
    )
    chk.check(
        "$script:BackupSchemaVersion = 1" in src and "$script:ScriptVersion = '1.0.0'" in src,
        f"{path.name}: schema + script version constants defined",
    )


def verify_dp_and_comms(chk: Checker, path: Path) -> None:
    print("")
    print("--- VerifyDpAndComms.ps1 ---")
    src, code_only, no_comments = check_common_ps1(chk, path, ["CheckOnly", "TestCamera", "TestBluetooth", "TestDp"])
    if not src:
        return

    # --- 1. CLI surface ---
    for label, pat in {
        "AdrenoLogPath default C:\\Users\\Public\\adreno750.log": r"\[string\]\$AdrenoLogPath\s*=\s*'C:\\Users\\Public\\adreno750\.log'",
        "UsbLogPath default C:\\Users\\Public\\winsheng_usb.log": r"\[string\]\$UsbLogPath\s*=\s*'C:\\Users\\Public\\winsheng_usb\.log'",
        "CameraLogPath default C:\\Users\\Public\\caihong_cam_stream.log": r"\[string\]\$CameraLogPath\s*=\s*'C:\\Users\\Public\\caihong_cam_stream\.log'",
        "BtLogPath default C:\\Users\\Public\\winsheng_bt.log": r"\[string\]\$BtLogPath\s*=\s*'C:\\Users\\Public\\winsheng_bt\.log'",
        "AudioLogPath default C:\\Users\\Public\\caihong_audio.log": r"\[string\]\$AudioLogPath\s*=\s*'C:\\Users\\Public\\caihong_audio\.log'",
    }.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: param {label}")
    chk.check("qcomcamera.log" in src, f"{path.name}: also probes C:\\Users\\Public\\qcomcamera.log")
    chk.check(
        "$script:RunAll = ([bool]$CheckOnly) -or ((-not $TestCamera) -and (-not $TestBluetooth) -and (-not $TestDp))" in src
        and "$script:RunDp = $script:RunAll -or [bool]$TestDp" in src
        and "$script:RunCamera = $script:RunAll -or [bool]$TestCamera" in src
        and "$script:RunBluetooth = $script:RunAll -or [bool]$TestBluetooth" in src,
        f"{path.name}: no -Test* switch (or -CheckOnly) runs all three sections; -Test* selects sections",
    )
    main_body = extract_function_body(src, "Invoke-Main")
    chk.check(
        "if ($script:RunDp) { Invoke-DpAudit }" in main_body
        and "if ($script:RunCamera) { Invoke-CameraAudit }" in main_body
        and "if ($script:RunBluetooth) { Invoke-BluetoothAudit }" in main_body,
        f"{path.name}: Invoke-Main runs the selected sections",
    )
    chk.check(
        "[int]$script:Counts['FAIL'] -gt 0" in main_body and "exit 1" in main_body and "exit 0" in main_body,
        f"{path.name}: exit code reflects FAIL count (1 on failures, 0 otherwise)",
    )
    chk.check(
        "OK=" in main_body and "WARN=" in main_body and "FAIL=" in main_body and "INFO=" in main_body and "SKIP=" in main_body,
        f"{path.name}: summary prints OK/WARN/FAIL/INFO/SKIP counts",
    )
    chk.check("$script:Counts = @{ OK = 0; WARN = 0; FAIL = 0; INFO = 0; SKIP = 0 }" in src, f"{path.name}: $script:Counts initialized with all levels")
    chk.check(
        "[ValidateSet('OK', 'WARN', 'FAIL', 'INFO', 'SKIP')]" in src,
        f"{path.name}: Add-Result accepts OK/WARN/FAIL/INFO/SKIP",
    )

    # --- 2. STRICT READ-ONLY enforcement ---
    forbidden_write = [
        (r"\bSet-ItemProperty\b", "Set-ItemProperty"),
        (r"\bNew-ItemProperty\b", "New-ItemProperty"),
        (r"\bRemove-ItemProperty\b", "Remove-ItemProperty"),
        (r"\bSet-Item\b", "Set-Item"),
        (r"\bNew-Item\b", "New-Item"),
        (r"\bRemove-Item\b", "Remove-Item"),
        (r"\bClear-Item\b", "Clear-Item"),
        (r"\bCopy-Item\b", "Copy-Item"),
        (r"\bMove-Item\b", "Move-Item"),
        (r"\bSet-Content\b", "Set-Content"),
        (r"\bAdd-Content\b", "Add-Content"),
        (r"\bClear-Content\b", "Clear-Content"),
        (r"\bOut-File\b", "Out-File"),
        (r"\bSet-Service\b", "Set-Service"),
        (r"\bNew-Service\b", "New-Service"),
        (r"\bStart-Service\b", "Start-Service"),
        (r"\bStop-Service\b", "Stop-Service"),
        (r"\bRestart-Service\b", "Restart-Service"),
        (r"\bStart-Process\b", "Start-Process"),
        (r"\bStop-Process\b", "Stop-Process"),
        (r"\bSet-NetAdapter\w*\b", "Set-NetAdapter*"),
        (r"\bEnable-NetAdapter\w*\b", "Enable-NetAdapter*"),
        (r"\bDisable-NetAdapter\w*\b", "Disable-NetAdapter*"),
        (r"\bRestart-Computer\b", "Restart-Computer"),
        (r"\bStop-Computer\b", "Stop-Computer"),
        (r"\bshutdown\b", "shutdown"),
        (r"\bpnputil\b", "pnputil"),
        (r"\breg\s+add\b", "reg add"),
        (r"\breg\s+delete\b", "reg delete"),
        (r"\breg\s+import\b", "reg import"),
        (r"\bpowercfg\s+/set", "powercfg /set*"),
        (r"\bpowercfg\s+/h\b", "powercfg /h"),
        (r"\bsc\.exe\b", "sc.exe"),
        (r"\bsc\s+config\b", "sc config"),
        (r"\bsc\s+stop\b", "sc stop"),
        (r"\bsc\s+start\b", "sc start"),
        (r"\bsc\s+delete\b", "sc delete"),
        (r"\bwevtutil\s+cl\b", "wevtutil cl"),
        (r"\bSet-WinUserLanguageList\b", "Set-WinUserLanguageList"),
        (r"\bInvoke-Expression\b", "Invoke-Expression"),
        (r"\.WriteAll\w+\s*\(", "File.WriteAll*"),
        (r"\.AppendAll\w+\s*\(", "File.AppendAll*"),
        (r"\.Delete\s*\(", "File.Delete"),
        (r"\.Create\s*\(", "File.Create"),
    ]
    for pat, label in forbidden_write:
        hits = re.findall(pat, code_only, re.IGNORECASE)
        chk.check(len(hits) == 0, f"{path.name}: READ-ONLY - no '{label}' in executable code", f"{len(hits)} hit(s)")
    chk.check(
        not re.search(r"RunAsAdministrator|IsInRole|WindowsBuiltInRole|Administrator", code_only, re.IGNORECASE),
        f"{path.name}: does NOT require Administrator privileges",
    )
    # The ONLY file API allowed is read-only open
    chk.check(
        "[System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, $share)" in src
        and "[System.IO.File]::Open" in src
        and len(re.findall(r"\[System\.IO\.File\]::Open\(", code_only)) == 1,
        f"{path.name}: single file open is read-only FileMode.Open / FileAccess.Read",
    )
    read_body = extract_function_body(src, "Read-LogText")
    chk.check(
        "[System.IO.FileShare]::ReadWrite" in read_body
        and "[System.IO.FileShare]::Delete" in read_body
        and "-bor" in read_body
        and "[System.IO.FileAccess]::Read" in read_body,
        f"{path.name}: Read-LogText opens logs with FileShare.ReadWrite | Delete and FileAccess.Read",
    )
    chk.check(
        "if (-not (Test-Path -LiteralPath $Path)) { return $null }" in read_body
        and "catch {" in read_body and "return $null" in read_body,
        f"{path.name}: Read-LogText returns $null safely when log missing/unreadable",
    )
    chk.check(
        "Add-Type -TypeDefinition $script:DisplayProbeSource -Language CSharp -ErrorAction Stop" in src,
        f"{path.name}: Add-Type used only for in-memory display probe (no file writes)",
    )
    chk.check(
        "$ErrorActionPreference = 'Continue'" in src and "$script:ScriptVersion = '1.0.0'" in src,
        f"{path.name}: script version + non-terminating native stderr handling",
    )
    chk.check(
        "read-only (no registry/service/driver writes)" in src,
        f"{path.name}: banner declares read-only mode",
    )

    # --- 3. DP section ---
    dp_body = extract_function_body(src, "Invoke-DpAudit")
    chk.check("Write-Section 'Type-C DP Alt-Mode (QcomUsb v2.6.3.0 + Adreno750 Target 1 + DP audio)'" in dp_body, f"{path.name}: section header 'Type-C DP Alt-Mode'")
    chk.check("$script:ExpectedQcomUsbVersion = '2.6.3.0'" in src, f"{path.name}: expected QcomUsb version 2.6.3.0")
    chk.check(
        "-Label 'QcomUsb' -ServiceNames @('QcomUsb') -InstancePatterns @('ACPI\\CAIH0006*', 'ROOT\\QcomUsb*')" in dp_body,
        f"{path.name}: QcomUsb PnP matched by Service QcomUsb / ACPI\\CAIH0006* / ROOT\\QcomUsb*",
    )
    chk.check(
        "C:\\Windows\\System32\\drivers\\QcomUsb.sys" in dp_body,
        f"{path.name}: QcomUsb.sys driver file info reported",
    )
    chk.check(
        "$enumRoot = 'HKLM:\\SYSTEM\\CurrentControlSet\\Enum\\ACPI\\CAIH0006'" in dp_body
        and "Test-Path -LiteralPath $enumRoot" in dp_body
        and "Get-ChildItem -LiteralPath $enumRoot" in dp_body
        and "'Device Parameters'" in dp_body,
        f"{path.name}: QcomUsb Enum registry inspected read-only (Enum\\ACPI\\CAIH0006 + instances + Device Parameters)",
    )
    chk.check(
        "Get-ItemProperty -LiteralPath $inst.PSPath" in dp_body and "Get-Item -LiteralPath $dpPath" in dp_body,
        f"{path.name}: QcomUsb Enum registry reads use Get-ItemProperty / Get-Item only",
    )
    for field in ["ORI=\\d+", "PHY mode=", "4LN=", "dpaux=", "aux_ok=", "aux_ori=", "dp_defer=", "dpnocb=", "FLIPS="]:
        chk.check(field in dp_body, f"{path.name}: QcomUsb telemetry field {field.replace(chr(92), '')} parsed from winsheng_usb.log")
    chk.check(
        "=== WinQcomUsb .* v\\d" in dp_body,
        f"{path.name}: QcomUsb log banner matched",
    )
    chk.check(
        "if (($null -ne $dpNoCb) -and ($dpNoCb -gt 0)) {" in dp_body and "dpnocb=" in dp_body,
        f"{path.name}: DP AltMode callback-missing events (dpnocb>0) escalate to WARN",
    )
    chk.check(
        "if (($null -ne $dpaux) -and ($dpaux -gt 0) -and ($null -ne $auxOk) -and ($auxOk -eq 0)) {" in dp_body,
        f"{path.name}: DP AUX attempted with zero successes (dpaux>0, aux_ok=0) escalates to WARN",
    )
    chk.check(
        "Get-LastMatchIndex -Lines $adrLines -Pattern 'dp: LINK TRAINED'" in dp_body
        and "Get-LastMatchIndex -Lines $adrLines -Pattern 'dp: LINK TRAIN FAILED|dp: train failed'" in dp_body
        and "($trainFailIdx -gt $trainOkIdx)" in dp_body,
        f"{path.name}: Adreno750 DP link status uses the LATEST of LINK TRAINED vs LINK TRAIN FAILED",
    )
    chk.check(
        "DxgkCbIndicateChildStatus\\(target=1, connected=1\\)" in dp_body
        and "DxgkCbIndicateChildStatus\\(target=1, connected=0\\)" in dp_body,
        f"{path.name}: Adreno750 Target 1 child status (connected=1/0) parsed",
    )
    chk.check(
        "disp: DPU10 CTL1 .* LIVE \\d+x\\d+@\\d+Hz" in dp_body
        and "disp: DPU10 CTL1 \\(DP\\) pipeline disabled" in dp_body,
        f"{path.name}: Adreno750 DPU10 CTL1 LIVE / pipeline disabled states parsed",
    )
    chk.check(
        "disp: CommitVidPn src=\\d+.*tgt1=" in dp_body and "tgt1=(\\d+)" in dp_body,
        f"{path.name}: Adreno750 CommitVidPn tgt1= presence parsed",
    )
    chk.check(
        "dp: audio enabled rate=\\d+ ch=\\d+ bits=\\d+" in dp_body,
        f"{path.name}: Adreno750 DP audio enable line parsed",
    )
    chk.check(
        "$adrText = Read-LogText -Path $AdrenoLogPath -MaxBytes 262144" in dp_body
        and "$usbText = Read-LogText -Path $UsbLogPath -MaxBytes 131072" in dp_body,
        f"{path.name}: Adreno750 + QcomUsb logs read tail via Read-LogText",
    )
    chk.check(
        "Get-DisplayProbeRows" in code_only and "Start-Process" not in code_only,
        f"{path.name}: display probe runs in-process via C# EnumDisplayDevices (no external process)",
    )
    probe_src = extract_function_body(src, "Get-DisplayProbeRows")
    chk.check(
        "[CaihongCommsVerify.DisplayProbe]::GetDisplays()" in probe_src and "-split '\\|'" in probe_src,
        f"{path.name}: Get-DisplayProbeRows parses pipe-delimited display probe rows",
    )
    display_section = src
    chk.check(
        "DllImport(\"user32.dll\", CharSet = CharSet.Unicode)]" in display_section
        and "EnumDisplayDevices" in display_section
        and "EnumDisplaySettings" in display_section
        and "DISPLAY_DEVICE" in display_section
        and "DEVMODE" in display_section
        and "StateFlags" in display_section
        and "public static string[] GetDisplays()" in display_section,
        f"{path.name}: C# DisplayProbe: EnumDisplayDevices + EnumDisplaySettings + DISPLAY_DEVICE/DEVMODE/StateFlags/GetDisplays",
    )
    chk.check(
        "EnumDisplayDevices(null, i, ref dd, 0)" in display_section
        and "EnumDisplayDevices(dd.DeviceName, m, ref mon, 0)" in display_section
        and "EnumDisplaySettings(dd.DeviceName, -1, ref dm)" in display_section
        and "dm.dmPelsWidth + \"x\" + dm.dmPelsHeight + \"@\" + dm.dmDisplayFrequency + \"Hz/\" + dm.dmBitsPerPel + \"bpp\"" in display_section,
        f"{path.name}: C# DisplayProbe enumerates adapters, monitors and current mode WxH@Hz/bpp",
    )
    chk.check(
        "if (-not ('CaihongCommsVerify.DisplayProbe' -as [type])) {" in probe_src
        and "Add-Type -TypeDefinition $script:DisplayProbeSource -Language CSharp -ErrorAction Stop" in probe_src
        and "catch {" in probe_src,
        f"{path.name}: Add-Type guarded (compiled once, failures become WARN)",
    )
    chk.check(
        "(([int]$d.Flags -band 1) -ne 0)" in dp_body
        and "(([int]$d.Flags -band 4) -ne 0)" in dp_body,
        f"{path.name}: display StateFlags checked with -band 1 (attached) / -band 4 (primary)",
    )
    chk.check(
        "if ($activeAdapters.Count -ge 2) {" in dp_body
        and "Multi-display active: " in dp_body
        and "if ($activeAdapters.Count -eq 1) {" in dp_body
        and "else {" in dp_body,
        f"{path.name}: active display count -> multi-display OK / single INFO / none WARN",
    )
    chk.check(
        "EnumDisplayDevices returned no display adapters." in dp_body,
        f"{path.name}: display probe failure produces WARN (no hard crash)",
    )
    chk.check(
        "DisplayPort" in src or "displayport" in src,
        f"{path.name}: DP audio endpoint matching regex includes displayport",
    )
    chk.check(
        "(?i)display\\s*port|displayport|display audio|dp audio|hdmi|digital output|monitor audio|adreno|sm8650" in dp_body,
        f"{path.name}: DP/HDMI audio render endpoint matcher (displayport / display audio / dp audio / hdmi / digital output)",
    )
    chk.check(
        "Get-MmAudioEndpoints -Flow 'Render'" in dp_body
        and "DP/HDMI audio render endpoint: " in dp_body
        and "No DP/HDMI audio render endpoint enumerated in MMDevices" in dp_body,
        f"{path.name}: DP audio endpoints enumerated from MMDevices Render with OK/WARN reporting",
    )
    chk.check(
        "$script:MmAudioBase = 'HKLM:\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio'" in src,
        f"{path.name}: MMDevices audio base key present",
    )
    mm_body = extract_function_body(src, "Get-MmAudioEndpoints")
    chk.check(
        "[ValidateSet('Render', 'Capture')][string]$Flow" in mm_body
        and "$script:MmAudioBase + '\\' + $Flow" in mm_body
        and "Get-ChildItem -LiteralPath $base" in mm_body
        and "'DeviceState'" in mm_body
        and "Join-Path $epPath 'Properties'" in mm_body,
        f"{path.name}: Get-MmAudioEndpoints reads Render/Capture endpoints, DeviceState and Properties read-only",
    )
    chk.check(
        "FriendlyNameProp" in mm_body and "DeviceDescProp" in mm_body and "InterfaceNameProp" in mm_body
        and "DeviceFormatProp" in mm_body and "OemFormatProp" in mm_body,
        f"{path.name}: Get-MmAudioEndpoints reads FriendlyName / DeviceDesc / InterfaceName / DeviceFormat / OEMFormat PKEYs",
    )
    chk.check(
        "$script:FriendlyNameProp = '{a45c254e-df1c-4efd-8020-67d146a850e0},14'" in src
        and "$script:DeviceFormatProp = '{f19f064d-082c-4e27-bc73-6882a1bb8e4c},0'" in src
        and "$script:OemFormatProp = '{e4870e26-3cc5-4cd2-ba46-ca0a9a70ed04},3'" in src,
        f"{path.name}: MMDevices PKEY property names exact",
    )
    chk.check(
        "HKLM:\\SYSTEM\\CurrentControlSet\\Enum\\SWD\\MMDEVAPI\\" in mm_body
        and "$pk2.GetValue('ParentId')" in mm_body
        and "$epId = '{0.0.0.00000000}.' + $guid" in mm_body
        and "if ($Flow -eq 'Capture') { $epId = '{0.0.1.00000000}.' + $guid }" in mm_body,
        f"{path.name}: endpoint ParentId resolved via SWD\\MMDEVAPI\\{{0.0.0/1.00000000}}.{{guid}} (BTHHFENUM / HFP matching source)",
    )
    chk.check(
        "if ($State -eq 1) { return 'Active' }" in extract_function_body(src, "Get-EndpointStateText"),
        f"{path.name}: MMDevices DeviceState 1 = Active",
    )
    fmt_json = extract_function_body(src, "ConvertFrom-AudioFormatBlob")
    chk.check(
        "if ($tag -ne 0xFFFE -and $tag -ne 1 -and $tag -ne 3) { continue }" in fmt_json
        and "$ch -lt 1 -or $ch -gt 16" in fmt_json
        and "$rate -lt 8000 -or $rate -gt 384000" in fmt_json
        and "$bits -lt 8 -or $bits -gt 64" in fmt_json,
        f"{path.name}: ConvertFrom-AudioFormatBlob validates WAVEFORMATEX tag (0xFFFE/1/3), channels 1..16, rate 8000..384000, bits 8..64",
    )
    chk.check(
        "if ($off -ne 0 -and $off -ne 8) { [void]$candidates.Add($off) }" in fmt_json
        and "[void]$candidates.Add(0)" in fmt_json and "[void]$candidates.Add(8)" in fmt_json,
        f"{path.name}: ConvertFrom-AudioFormatBlob scans candidate offsets 0 / 8 / even fallback",
    )

    # --- 4. Camera section ---
    cam_body = extract_function_body(src, "Invoke-CameraAudit")
    chk.check("Write-Section 'Camera (QcomCamera v5.1.0.0 PnP + AE/AWB + capture enumeration)'" in cam_body, f"{path.name}: section header Camera (QcomCamera v5.1.0.0 ...)")
    chk.check("$script:ExpectedCameraVersion = '5.1.0.0'" in src, f"{path.name}: expected QcomCamera version 5.1.0.0")
    chk.check(
        "-Label 'QcomCamera' -ServiceNames @('QcomCamera') -InstancePatterns @('ACPI\\CAIH0009*', 'ROOT\\QcomCamera*')" in cam_body
        and "C:\\Windows\\System32\\drivers\\QcomCamera.sys" in cam_body,
        f"{path.name}: QcomCamera PnP matched by Service QcomCamera / ACPI\\CAIH0009* / ROOT\\QcomCamera* + QcomCamera.sys",
    )
    chk.check(
        "Write-ServiceStateInfo -Label 'QcomCamera' -Name 'QcomCamera'" in cam_body
        and "Write-ServiceStateInfo -Label 'Camera FrameServer' -Name 'FrameServer'" in cam_body,
        f"{path.name}: QcomCamera and FrameServer service states reported (read-only)",
    )
    chk.check(
        "$logCandidates.Add([string]$CameraLogPath)" in cam_body
        and "'C:\\Users\\Public\\qcomcamera.log', 'C:\\Users\\Public\\caihong_cam.log', 'C:\\Users\\Public\\winsheng_cam.log'" in cam_body
        and "$primaryTxt = Read-LogText -Path ([string]$CameraLogPath) -MaxBytes 262144" in cam_body,
        f"{path.name}: camera log fallback chain (primary -CameraLogPath + qcomcamera.log + caihong_cam.log + winsheng_cam.log)",
    )
    chk.check(
        "if (($null -ne $txt) -and ($txt -match '\\[CAM_AE_AWB\\]')) {" in cam_body,
        f"{path.name}: picks the first camera log containing [CAM_AE_AWB] lines",
    )
    chk.check(
        "Add-Result 'INFO' ('Camera log not present yet: ' + [string]$p)" in cam_body
        and "Add-Result 'INFO' ('Camera log present: ' + [string]$p" in cam_body,
        f"{path.name}: missing camera logs reported as INFO (not a fatal failure)",
    )
    chk.check(
        "=== WinQcomCamera v\\d" in cam_body,
        f"{path.name}: QcomCamera banner matched (WinQcomCamera vX)",
    )
    ae_body = extract_function_body(src, "Test-CameraAeAwb")
    chk.check(
        "$script:AeLumaMin = 85" in src
        and "$script:AeLumaMax = 160" in src
        and "$script:AwbGainMinX64 = 42" in src
        and "$script:AwbGainMaxX64 = 118" in src,
        f"{path.name}: AE luma thresholds 85..160 and AWB gain thresholds 42..118 (Q8) defined",
    )
    chk.check(
        "Get-LinesMatching -Lines $lines -Pattern '\\[CAM_AE_AWB\\]'" in ae_body,
        f"{path.name}: AE/AWB parser reads [CAM_AE_AWB] lines",
    )
    for field in ["y=(\\d+)", "ema=(\\d+)", "rgb=(\\d+/\\d+/\\d+)", "exp=(\\d+)", "gx64=(\\d+)", "wb=(\\d+/\\d+)", "frame=(\\d+)"]:
        chk.check(field in ae_body, f"{path.name}: [CAM_AE_AWB] field {field} parsed")
    chk.check(
        "if (($y -ge [int]$script:AeLumaMin) -and ($y -le [int]$script:AeLumaMax)) {" in ae_body
        and "Camera AE luma converged: y=" in ae_body
        and "Camera AE luma y=" in ae_body,
        f"{path.name}: AE luma inside [AeLumaMin..AeLumaMax] -> OK else WARN",
    )
    chk.check(
        "elseif (($gx64 -lt [int]$script:AwbGainMinX64) -or ($gx64 -gt [int]$script:AwbGainMaxX64)) {" in ae_body
        and "if (($n -lt [int]$script:AwbGainMinX64) -or ($n -gt [int]$script:AwbGainMaxX64)) { $awbOk = $false }" in ae_body
        and "Camera AWB gains within clamped range " in ae_body
        and "Camera AWB gains outside expected clamped range " in ae_body,
        f"{path.name}: AWB gx64 + wb channels checked against clamped range -> OK/WARN",
    )
    chk.check(
        "Camera log has no [CAM_AE_AWB] lines yet" in ae_body,
        f"{path.name}: missing [CAM_AE_AWB] stats -> WARN hint to open Camera app",
    )
    chk.check(
        "(?i)\\bFAILED\\b|\\bFATAL\\b|\\bBSOD\\b|timeout|\\[ERR\\]" in cam_body
        and "Camera log: no FAILED/FATAL/timeout/[ERR] lines found in the tail window." in cam_body,
        f"{path.name}: camera log error scan (FAILED/FATAL/BSOD/timeout/[ERR]) with OK/WARN",
    )
    chk.check(
        "'C:\\Users\\Public\\caihong_rear_frame.pgm', 'C:\\Users\\Public\\caihong_front_frame.pgm'" in cam_body
        and "Age=" in cam_body,
        f"{path.name}: preview frame PGM files (rear/front) reported with size, mtime and age",
    )
    chk.check(
        "Get-PnpDeviceRows -ServiceNames @() -InstancePatterns @() -ClassNames @('Camera', 'Image')" in cam_body
        and "PnP camera device: " in cam_body,
        f"{path.name}: PnP Camera/Image class devices enumerated",
    )
    chk.check(
        "$script:DshVideoInputCategory = '{860bb310-5d01-11d0-bd3b-00a0c911ce86}'" in src
        and "$script:KsCategoryVideoCamera = '{e5323777-f976-4f5b-9b55-b94699c46e44}'" in src
        and "$script:KsCategoryCapture = '{65e8773d-8f56-11d0-a3b9-00a0c9223196}'" in src,
        f"{path.name}: capture interface GUIDs exact (DirectShow VideoInputDeviceCategory / KSCATEGORY_VIDEO_CAMERA / KSCATEGORY_CAPTURE)",
    )
    chk.check(
        "$dsBase = 'HKLM:\\SOFTWARE\\Classes\\CLSID\\' + $script:DshVideoInputCategory + '\\Instance'" in cam_body
        and "$k.GetValue('FriendlyName')" in cam_body
        and "DirectShow VideoInputDeviceCategory (" in cam_body,
        f"{path.name}: DirectShow VideoInputDeviceCategory\\Instance enumerated read-only",
    )
    chk.check(
        "Get-DeviceClassInstanceNames -ClassGuid $script:KsCategoryVideoCamera" in cam_body
        and "Get-DeviceClassInstanceNames -ClassGuid $script:KsCategoryCapture" in cam_body
        and "WinRT MediaCapture KSCATEGORY_VIDEO_CAMERA (" in cam_body
        and "DirectShow/Ks KSCATEGORY_CAPTURE (" in cam_body,
        f"{path.name}: WinRT MediaCapture (KSCATEGORY_VIDEO_CAMERA) + Ks KSCATEGORY_CAPTURE interfaces enumerated",
    )
    cls_body = extract_function_body(src, "Get-DeviceClassInstanceNames")
    chk.check(
        "$keyPath = 'HKLM:\\SYSTEM\\CurrentControlSet\\Control\\DeviceClasses\\' + $ClassGuid" in cls_body
        and "Get-ChildItem -LiteralPath $keyPath" in cls_body
        and ".Replace('#', '\\')" in cls_body,
        f"{path.name}: DeviceClasses instances read from Control\\DeviceClasses\\<GUID> (read-only) with # unescaped",
    )
    chk.check(
        "if (($dsNames.Count -gt 0) -or ($winrtInst.Count -gt 0) -or ($capInst.Count -gt 0)) {" in cam_body
        and "Capture device enumeration succeeded in at least one of DirectShow / WinRT MediaCapture / Ks capture classes." in cam_body
        and "No capture interfaces enumerated by DirectShow, WinRT MediaCapture, or Ks capture classes" in cam_body,
        f"{path.name}: capture enumeration summary OK if any interface exists, WARN if driver loaded without AVStream registration",
    )

    # --- 5. Bluetooth / Audio section ---
    bt_body = extract_function_body(src, "Invoke-BluetoothAudit")
    chk.check(
        "Write-Section 'Bluetooth HFP / Audio (QcomBt7850 v2.2.5.1 + CaihongAudio v1.2.8.0)'" in bt_body,
        f"{path.name}: section header 'Bluetooth HFP / Audio'",
    )
    chk.check("$script:ExpectedBtVersion = '2.2.5.1'" in src and "$script:ExpectedAudioVersion = '1.2.8.0'" in src, f"{path.name}: expected QcomBt7850 2.2.5.1 + CaihongAudio 1.2.8.0 versions")
    chk.check(
        "-Label 'QcomBt7850' -ServiceNames @('QcomBt7850') -InstancePatterns @('ACPI\\CAIH0007*', 'ACPI\\QCOM85B0*', 'ROOT\\CAIHBT*')" in bt_body
        and "C:\\Windows\\System32\\drivers\\QcomBt7850.sys" in bt_body,
        f"{path.name}: QcomBt7850 PnP matched by Service QcomBt7850 / ACPI\\CAIH0007* / ACPI\\QCOM85B0* / ROOT\\CAIHBT*",
    )
    chk.check(
        "Write-ServiceStateInfo -Label 'QcomBt7850' -Name 'QcomBt7850'" in bt_body
        and "Write-ServiceStateInfo -Label 'Bluetooth' -Name 'bthserv'" in bt_body,
        f"{path.name}: QcomBt7850 + bthserv service states reported (read-only)",
    )
    chk.check(
        "$btText = Read-LogText -Path $BtLogPath -MaxBytes 131072" in bt_body
        and "QcomBt7850\\.sys v\\d" in bt_body
        and "'BT 5\\.3 FW ACTIVE'" in bt_body
        and "'\\[RESUME\\] UART restore OK'" in bt_body
        and "irq=\\d+.*fb=\\d+.*aclDrop=\\d+" in bt_body
        and "QcomBt7850 summary: irq=" in bt_body,
        f"{path.name}: winsheng_bt.log banner, BT 5.3 FW ACTIVE, [RESUME] UART restore OK and runtime summary (irq/aclDrop/...) parsed",
    )
    for field in ["aclDrop=(\\d+)", "aclHi=(\\d+)", "scoDrop=(\\d+)", "resume=(\\d+)"]:
        chk.check(field in bt_body, f"{path.name}: QcomBt7850 summary field {field} parsed")
    chk.check(
        "Get-LinesMatching -Lines $btLines -Pattern '\\[ERR\\]'" in bt_body
        and "QcomBt7850 log: no [ERR] lines in the tail window." in bt_body
        and "QcomBt7850 log: " in bt_body,
        f"{path.name}: QcomBt7850 [ERR] count reported (OK when zero, WARN otherwise)",
    )
    chk.check(
        "Get-MmAudioEndpoints -Flow 'Capture'" in bt_body
        and "$hfpRender" in bt_body and "$hfpCapture" in bt_body
        and "([string]$ep.ParentId -match '(?i)BTHHFENUM') -or ([string]$ep.JoinedText -match '(?i)hands-?free|\\bHFP\\b|bluetooth.*headset')" in bt_body,
        f"{path.name}: HFP endpoints found via ParentId BTHHFENUM OR FriendlyName Hands-Free/HFP/Bluetooth headset (Render + Capture)",
    )
    chk.check(
        "HFP Hands-Free render endpoint: " in bt_body
        and "HFP Hands-Free capture endpoint: " in bt_body
        and "No Hands-Free (HFP) audio endpoint enumerated in MMDevices Render/Capture" in bt_body,
        f"{path.name}: HFP Render/Capture endpoints reported with OK; absence -> WARN",
    )
    chk.check(
        "HFP render endpoint present but HFP capture (headset mic) endpoint not enumerated yet." in bt_body
        and "HFP capture endpoint present but HFP render (headset speaker) endpoint not enumerated yet." in bt_body,
        f"{path.name}: one-sided HFP endpoint enumeration -> WARN",
    )
    chk.check(
        "endpoint presence only; run a live HFP call to validate SCO audio" in bt_body
        and "no sideband PCM path; outbound SCO writes are rejected by design" in bt_body
        and "HFP endpoint presence is not proof of SCO audio" in bt_body,
        f"{path.name}: HFP check wording stays cautious (endpoint presence only, no sideband PCM / SCO audio not claimed)",
    )
    chk.check(
        "Get-PnpDeviceRows -ServiceNames @() -InstancePatterns @('BTHENUM*', 'BTHHFENUM*', 'BTH\\*') -ClassNames @('Bluetooth')" in bt_body
        and "Bluetooth PnP devices=" in bt_body,
        f"{path.name}: Bluetooth PnP devices (BTHENUM / BTHHFENUM / BTH + Bluetooth class) enumerated",
    )
    chk.check(
        "No Bluetooth PnP devices found (radio off or QcomBt7850/BthMini not started)." in bt_body,
        f"{path.name}: zero Bluetooth devices -> WARN",
    )
    chk.check(
        "$script:AudioParamsKey = 'HKLM:\\SYSTEM\\CurrentControlSet\\Services\\CaihongAudio\\Parameters'" in src,
        f"{path.name}: CaihongAudio Parameters registry path exact",
    )
    chk.check(
        "-Label 'CaihongAudio' -ServiceNames @('CaihongAudio') -InstancePatterns @('ACPI\\CAIH0005*', 'ROOT\\CaihongAudio*', 'ROOT\\CAIHAUD*')" in bt_body
        and "C:\\Windows\\System32\\drivers\\CaihongAudio.sys" in bt_body
        and "Write-ServiceStateInfo -Label 'CaihongAudio' -Name 'CaihongAudio'" in bt_body,
        f"{path.name}: CaihongAudio PnP (Service CaihongAudio / ACPI\\CAIH0005* / ROOT\\CaihongAudio* / ROOT\\CAIHAUD*) + service state",
    )
    chk.check(
        "Get-RegistryDwordOrDefault -Path $script:AudioParamsKey -Name 'EqPreset' -DefaultValue 0" in bt_body
        and "Get-RegistryDwordOrDefault -Path $script:AudioParamsKey -Name 'SwapLR' -DefaultValue 0" in bt_body,
        f"{path.name}: reads EqPreset + SwapLR from CaihongAudio Parameters (default 0 when missing, read-only)",
    )
    chk.check(
        "$script:EqNames = @('Balanced', 'Voice', 'Media', 'Night')" in src
        and "CaihongAudio EqPreset=" in bt_body
        and "is outside 0..3 (Balanced/Voice/Media/Night)." in bt_body,
        f"{path.name}: EqPreset 0..3 mapped to Balanced / Voice / Media / Night, out-of-range -> WARN",
    )
    chk.check(
        "CaihongAudio SwapLR=" in bt_body
        and "normal L/R" in bt_body and "180-degree swapped L/R" in bt_body
        and "is outside 0..1." in bt_body,
        f"{path.name}: SwapLR 0/1 status reported, out-of-range -> WARN",
    )
    reg_dw_body = extract_function_body(src, "Get-RegistryDwordOrDefault")
    chk.check(
        "Get-Item -LiteralPath $Path -ErrorAction Stop" in reg_dw_body
        and "$key.GetValueNames()" in reg_dw_body
        and "$key.GetValue($Name)" in reg_dw_body
        and "foreach ($n in @($key.GetValueNames())) {" in reg_dw_body,
        f"{path.name}: Get-RegistryDwordOrDefault reads values via Get-Item/GetValue only (read-only)",
    )
    chk.check(
        "$script:ExpectedSpeakerChannels = 2" in src
        and "$script:ExpectedSpeakerRate = 48000" in src
        and "$script:ExpectedSpeakerBits = 16" in src,
        f"{path.name}: expected speaker format constants 2 ch @ 48000 Hz / 16-bit",
    )
    chk.check(
        "([string]$ep.JoinedText -match '(?i)CaihongAudio|OnePlus Pad Pro|CAIH0005|CAIHAUD')" in bt_body,
        f"{path.name}: 6-speaker render endpoint matched by CaihongAudio / OnePlus Pad Pro / CAIH0005 / CAIHAUD",
    )
    chk.check(
        "if (([int]$fmt.Channels -ne [int]$script:ExpectedSpeakerChannels) -or ([int]$fmt.Rate -ne [int]$script:ExpectedSpeakerRate) -or ([int]$fmt.Bits -ne [int]$script:ExpectedSpeakerBits)) { $chOk = $false }" in bt_body
        and "CaihongAudio render endpoint active: " in bt_body
        and "CaihongAudio render endpoint active but format differs from expected " in bt_body
        and "CaihongAudio render endpoint present but not Active: " in bt_body,
        f"{path.name}: Active CaihongAudio render endpoint with 2ch/48000Hz/16-bit -> OK, format mismatch or inactive -> WARN",
    )
    chk.check(
        "$auText = Read-LogText -Path $AudioLogPath -MaxBytes 131072" in bt_body
        and "=== CaihongAudio v\\d" in bt_body
        and "'\\[AMP\\] AW88261 probe'" in bt_body
        and "$script:ExpectedAmpMask = 0x3F" in src
        and "CaihongAudio AW88261 probe: 6/6 amps found (mask=0x3F)" in bt_body,
        f"{path.name}: caihong_audio.log banner + [AMP] AW88261 probe mask compared against 0x3F (6/6 amps) -> OK/WARN",
    )
    chk.check(
        "Get-RegexHexValue -Text $ampLine -Pattern 'a=0x([0-9a-fA-F]+)'" in bt_body
        and "[Convert]::ToInt32($m.Groups[1].Value, 16)" in extract_function_body(src, "Get-RegexHexValue"),
        f"{path.name}: AW88261 probe mask parsed as hex (a=0x...)",
    )
    chk.check(
        "'\\[DSP\\] SwapLR/EqPreset'" in bt_body
        and "AudioReach 8ch TDM graph OPEN OK" in bt_body
        and "CODEC_TX3 READY" in bt_body,
        f"{path.name}: [DSP] SwapLR/EqPreset, AudioReach 8ch TDM graph OPEN OK and CODEC_TX3 READY lines reported",
    )
    chk.check(
        "Get-LinesMatching -Lines $auLines -Pattern '\\[AR\\] cmd timeout'" in bt_body
        and "CaihongAudio log: no [AR] cmd timeout lines in the tail window." in bt_body
        and "CaihongAudio log: no [ERR] lines in the tail window." in bt_body,
        f"{path.name}: [AR] cmd timeout and [ERR] counts reported (OK when zero, WARN otherwise)",
    )

    # --- 6. Cross-cutting helper assertions ---
    pnp_body = extract_function_body(src, "Get-PnpDeviceRows")
    chk.check(
        "Get-CimInstance -ClassName Win32_PnPEntity -ErrorAction Stop" in pnp_body
        and "Get-CimInstance -ClassName Win32_PnPSignedDriver -ErrorAction Stop" in pnp_body
        and "if ($svc -ieq $s) { $match = $true; break }" in pnp_body
        and "if ($id -like $p) { $match = $true; break }" in pnp_body
        and "if ([string]$sd.DeviceID -eq [string]$r.PNPDeviceID) {" in pnp_body,
        f"{path.name}: Get-PnpDeviceRows queries Win32_PnPEntity + Win32_PnPSignedDriver via CIM (read-only), matches Service / Class / Instance pattern",
    )
    ver_body = extract_function_body(src, "Test-VersionAtLeast")
    chk.check(
        "if ([int]$a[$i] -gt [int]$e[$i]) { return $true }" in ver_body
        and "if ([int]$a[$i] -lt [int]$e[$i]) { return $false }" in ver_body
        and "return $true" in ver_body,
        f"{path.name}: Test-VersionAtLeast compares 4-part versions (equal or newer accepted)",
    )
    pnp_audit_body = extract_function_body(src, "Invoke-PnpAudit")
    chk.check(
        "if (-not $statusOk) { $lvl = 'FAIL' }" in pnp_audit_body
        and "is older than expected " in pnp_audit_body
        and ">= expected " in pnp_audit_body
        and "matches expected " in pnp_audit_body
        and "PnP device not found." in pnp_audit_body,
        f"{path.name}: PnP audit: absent device -> WARN, Status!=OK -> FAIL, older version -> WARN, matching/newer -> OK",
    )
    svc_body = extract_function_body(src, "Get-ServiceStateSummary")
    chk.check(
        "Get-CimInstance -ClassName Win32_Service -Filter $filter -ErrorAction Stop" in svc_body
        and "State = [string]$svc.State" in svc_body
        and "StartMode = [string]$svc.StartMode" in svc_body,
        f"{path.name}: Get-ServiceStateSummary reads Win32_Service State/StartMode via CIM (read-only)",
    )
    chk.check(
        "Get-CimInstance" in src and "Get-ItemProperty" in src and "Get-Item " in src,
        f"{path.name}: all system inspection goes through read-only CIM / registry Get-* cmdlets",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Static verification for OptimizeModernStandby.ps1 / VerifyDpAndComms.ps1")
    parser.add_argument("--root", default=None, help="Repository root (default: two levels above this script)")
    args = parser.parse_args()

    root = Path(args.root).resolve() if args.root else Path(__file__).resolve().parents[2]
    daily = root / "tools" / "DailyPolish"
    optimize = daily / "OptimizeModernStandby.ps1"
    dpcomms = daily / "VerifyDpAndComms.ps1"

    chk = Checker()
    verify_optimize_modern_standby(chk, optimize)
    verify_dp_and_comms(chk, dpcomms)
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())
