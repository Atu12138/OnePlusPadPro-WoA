#!/usr/bin/env python3
r"""
verify_tablet_debloat_and_4k60.py

Static verification suite for the Build Point 5 Daily-Driver Polish tools:
  1. tools/DailyPolish/OptimizeWin11TabletDebloat.ps1
  2. tools/DailyPolish/Configure4K60Players.ps1

Checks:
  1. File / encoding hygiene:
     - files exist, non-trivial size, valid ASCII (all bytes < 0x80), no BOM,
       no stray control characters, #requires -Version 5.1
  2. PowerShell 5.1 lexical validator (handles comments, strings, here-strings):
     - no unterminated strings / block comments / here-strings
     - balanced braces / parens / brackets
     - zero PS7-only constructs: no '?' characters at all (covers ??, ?., ternary),
       no &&, no ||, no ::new(), no -Parallel, no -AsHashtable, no utf8NoBOM,
       no Join-String / Test-Json
     - mutual exclusion of -CheckOnly / -Apply / -Restore (mode count + exit 2)
  3. OptimizeWin11TabletDebloat.ps1 behavior:
     - 25 DWORD registry targets parsed: Widgets/News, Search Bing, Consumer
       Features, SubscribedContent-*, TailoredExperiences, Edge battery tuning
     - 10 CEIP / CompatTelRunner telemetry tasks parsed and backed up
     - full JSON backup schema (registry existence/kind/value/base64/keyExisted,
       task existence/enabled state) with default path
       C:\ProgramData\CaihongDailyPolish\Win11TabletDebloat_backup.json
     - backup capture + JSON save strictly BEFORE first Set-RegistryTargetValue
       and Disable-TargetScheduledTask inside Invoke-Apply, with read-back
     - first-run original snapshot preserved via merge on repeated -Apply
     - -Restore restores original registry kinds/values, removes values and
       keys that did not exist before, restores original task enabled state
     - -CheckOnly performs zero writes
     - protected services list contains DisplayEnhancementService, SensrSvc,
       SensorService, Defender/Update/Store services, WinCaihongRemoteDbg,
       CaihongControlCenter, CaihongCornerGuard, WinShengGptGuard
     - zero service-mutation commands anywhere in either script
  4. Configure4K60Players.ps1 behavior (v1.1.0, backup SchemaVersion 2):
     - managed mpv.conf lines parsed: all required directives exact, unique
       keys, valid directive syntax, ytdl bracket balance, allowed key set
     - default path resolution via $env:APPDATA + mpv\mpv.conf (Join-Path)
     - byte-exact mpv.conf snapshot (base64 + SHA-256 + length + dir state)
       saved to JSON before Write-MpvConfigFile inside Invoke-Apply
     - first-run original preserved across repeated -Apply
     - -Restore writes back exact original bytes (SHA verified) or removes the
       created file and empty mpv folder, then restores registry backup entries
     - -CheckOnly performs zero writes
     - zero-copy audit extracts the 3 required ADRENO_* env vars with 1,
       checks Process/User/Machine scopes, and audits Edge HKLM policy
       HardwareAccelerationModeEnabled=1
     - 17 managed registry targets parsed (group/hive/key/name/kind/value):
         12 Media Foundation Transforms\Preferred values (3 HKLM views x
            H.264/HEVC/VP9/AV1 subtype GUIDs) -> QcomIris decoder MFT string
         1 Edge GPU policy HardwareAccelerationModeEnabled=1 DWORD
         4 PotPlayer HKCU Settings DXVA DWORDs (only when PotPlayer exists)
     - registry write helpers exist and backup keys/values before Apply;
       restore removes created values/keys and touch protected keys only when
       a real change is needed
     - -CheckOnly diagnostics include MF preferred decoder audit per codec/view
       and QcomIris MFT registration audit (DLLs, PE arch, CLSID InprocServer32,
       Transforms key, MFTFlags, decoder category) plus PotPlayer audit
     - strict protection invariants: ForbiddenTargetNames guards
       DisplayEnhancementService and EnableRuntimeIfpc; no registry target
       matches them or uses CurrentControlSet / \Services\ keys
  5. Cross-script safety invariants:
     - no service mutation commands, no Services registry paths, no Appx
       removal, no disk/partition commands, no -Recurse deletes, no
       hardcoded C:\Users\ profile paths

Exit code 0 only when all checks pass; prints 100% PASS summary.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple


ROOT = Path(__file__).resolve().parent
DEBLOAT_PS1 = ROOT / "OptimizeWin11TabletDebloat.ps1"
PLAYERS_PS1 = ROOT / "Configure4K60Players.ps1"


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
            for item in self.failed:
                print(f"  - {item}")
            print("RESULT: FAIL")
            return 1
        print("100% PASS - tablet debloat + 4K60 player configurator verified")
        return 0


# ---------------------------------------------------------------------------
# PowerShell 5.1 lexical helpers
# ---------------------------------------------------------------------------

def mask_ps(src: str) -> Tuple[str, List[str]]:
    """Return same-length masked code (comments/strings blanked, newlines kept)
    and a list of lexical errors. Indices in masked map 1:1 to raw source."""
    out = list(src)
    errors: List[str] = []
    n = len(src)

    def blank(start: int, end: int) -> None:
        for k in range(max(0, start), min(end, n)):
            if out[k] not in ("\r", "\n"):
                out[k] = " "

    i = 0
    while i < n:
        ch = src[i]
        # Block comment <# ... #>
        if src.startswith("<#", i):
            start = i
            i += 2
            depth = 1
            while i < n and depth > 0:
                if src.startswith("<#", i):
                    depth += 1
                    i += 2
                elif src.startswith("#>", i):
                    depth -= 1
                    i += 2
                else:
                    i += 1
            if depth != 0:
                errors.append(f"unterminated block comment at offset {start}")
            blank(start, i)
            continue
        # Line comment #
        if ch == "#":
            start = i
            while i < n and src[i] not in ("\r", "\n"):
                i += 1
            blank(start, i)
            continue
        # Here-string @' ... '@ or @" ... "@
        if ch == "@" and i + 1 < n and src[i + 1] in ("'", '"'):
            j = i + 2
            while j < n and src[j] in (" ", "\t"):
                j += 1
            if j < n and src[j] in ("\r", "\n"):
                quote = src[i + 1]
                if src[j] == "\r" and j + 1 < n and src[j + 1] == "\n":
                    j += 2
                else:
                    j += 1
                term = quote + "@"
                pos = j
                end_pos = -1
                while pos <= n:
                    k = pos
                    while k < n and src[k] in (" ", "\t"):
                        k += 1
                    if src.startswith(term, k):
                        end_pos = k + 2
                        break
                    nl = src.find("\n", pos)
                    if nl == -1:
                        break
                    pos = nl + 1
                if end_pos == -1:
                    errors.append(f"unterminated here-string at offset {i}")
                    blank(i, n)
                    i = n
                else:
                    blank(i, end_pos)
                    i = end_pos
                continue
        # Single-quoted string ('' escapes a literal quote)
        if ch == "'":
            start = i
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
                errors.append(f"unterminated single-quoted string at offset {start}")
            blank(start, i)
            continue
        # Double-quoted string (backtick escape, "" escape)
        if ch == '"':
            start = i
            i += 1
            closed = False
            while i < n:
                c = src[i]
                if c == "`":
                    i += 2
                    continue
                if c == '"':
                    if i + 1 < n and src[i + 1] == '"':
                        i += 2
                        continue
                    i += 1
                    closed = True
                    break
                i += 1
            if not closed:
                errors.append(f"unterminated double-quoted string at offset {start}")
            blank(start, i)
            continue
        # Backtick escape / line continuation outside strings
        if ch == "`":
            blank(i, i + 2)
            i += 2
            continue
        i += 1
    return "".join(out), errors


def check_balance(masked: str) -> List[str]:
    pairs = {"(": ")", "[": "]", "{": "}"}
    closing = {")": "(", "]": "[", "}": "{"}
    stack: List[Tuple[str, int]] = []
    errors: List[str] = []
    for idx, ch in enumerate(masked):
        if ch in pairs:
            stack.append((ch, idx))
        elif ch in closing:
            if not stack or stack[-1][0] != closing[ch]:
                errors.append(f"unmatched '{ch}' at offset {idx}")
                return errors
            stack.pop()
    for ch, idx in stack:
        errors.append(f"unclosed '{ch}' at offset {idx}")
    return errors


def find_matching(text: str, open_idx: int) -> int:
    pairs = {"(": ")", "[": "]", "{": "}"}
    if open_idx < 0 or open_idx >= len(text):
        return -1
    if text[open_idx] not in pairs:
        return -1
    stack: List[str] = []
    for i in range(open_idx, len(text)):
        ch = text[i]
        if ch in pairs:
            stack.append(pairs[ch])
        elif ch in (")", "]", "}"):
            if not stack or stack[-1] != ch:
                return -1
            stack.pop()
            if not stack:
                return i
    return -1


def extract_array_block(raw: str, masked: str, var_name: str) -> Optional[str]:
    pattern = r"\$script:" + re.escape(var_name) + r"\s*=\s*@\("
    m = re.search(pattern, masked)
    if not m:
        return None
    open_idx = masked.find("(", m.start())
    close_idx = find_matching(masked, open_idx)
    if close_idx == -1:
        return None
    return raw[open_idx + 1:close_idx]


def extract_functions(raw: str, masked: str) -> Dict[str, Tuple[str, str]]:
    funcs: Dict[str, Tuple[str, str]] = {}
    for m in re.finditer(r"(?i)\bfunction\s+([A-Za-z_][A-Za-z0-9_-]*)\s*\{", masked):
        name = m.group(1)
        open_idx = masked.find("{", m.start())
        close_idx = find_matching(masked, open_idx)
        if close_idx == -1:
            continue
        funcs[name] = (raw[open_idx + 1:close_idx], masked[open_idx + 1:close_idx])
    return funcs


def parse_single_quoted_strings(block: str) -> List[str]:
    res: List[str] = []
    i = 0
    n = len(block)
    while i < n:
        if block[i] == "'":
            i += 1
            buf: List[str] = []
            while i < n:
                if block[i] == "'":
                    if i + 1 < n and block[i + 1] == "'":
                        buf.append("'")
                        i += 2
                        continue
                    i += 1
                    break
                buf.append(block[i])
                i += 1
            res.append("".join(buf))
        else:
            i += 1
    return res


def parse_hashtable_lines(block: str) -> List[Dict[str, str]]:
    entries: List[Dict[str, str]] = []
    for line in block.splitlines():
        s = line.strip()
        if not s.startswith("@{"):
            continue
        m = re.match(r"^@\{(.*)\},?\s*$", s)
        body = m.group(1) if m else s
        fields: Dict[str, str] = {}
        for fm in re.finditer(
            r"([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(?:'((?:[^']|'')*)'|([^;}\s]+))",
            body,
        ):
            key = fm.group(1)
            if fm.group(2) is not None:
                val = fm.group(2).replace("''", "'")
            else:
                val = fm.group(3)
            fields[key] = val
        if fields:
            entries.append(fields)
    return entries


def missing_tokens(haystack: str, tokens: List[str]) -> List[str]:
    return [tok for tok in tokens if tok not in haystack]


def find_service_mutations(text: str) -> List[str]:
    pattern = re.compile(
        r"(?i)\b(?:Stop-Service|Start-Service|Restart-Service|Set-Service|"
        r"Suspend-Service|Resume-Service|Remove-Service|New-Service|"
        r"Disable-Service|Enable-Service|sc\.exe|net\.exe)\b"
        r"|\bsc\s+(?:stop|start|config|delete)\b"
        r"|\bnet\s+(?:stop|start)\b"
    )
    return [m.group(0) for m in pattern.finditer(text)]


# ---------------------------------------------------------------------------
# Shared assertions for both scripts
# ---------------------------------------------------------------------------

def check_file_and_syntax(chk: Checker, label: str, path: Path) -> Tuple[str, str, Dict[str, Tuple[str, str]]]:
    exists = path.is_file()
    chk.check(exists, f"{label}: file exists ({path.name})")
    data = path.read_bytes() if exists else b""
    chk.check(len(data) > 8000, f"{label}: non-trivial script size ({len(data)} bytes)")
    chk.check(not data.startswith(b"\xef\xbb\xbf"), f"{label}: no UTF-8 BOM (pure ASCII)")
    ascii_ok = all(byte < 0x80 for byte in data)
    chk.check(ascii_ok, f"{label}: pure ASCII (all bytes < 0x80)")
    ctrl_ok = all(byte in (9, 10, 13) or byte >= 32 for byte in data)
    chk.check(ctrl_ok, f"{label}: no stray control characters")
    src = data.decode("ascii", errors="replace")
    chk.check(src.startswith("#requires -Version 5.1"), f"{label}: starts with #requires -Version 5.1")
    chk.check("$ErrorActionPreference = 'Stop'" in src, f"{label}: sets ErrorActionPreference = Stop")

    masked, lex_errors = mask_ps(src)
    chk.check(not lex_errors, f"{label}: lexer finds no unterminated strings/comments/here-strings", "; ".join(lex_errors[:3]))
    bal_errors = check_balance(masked)
    chk.check(not bal_errors, f"{label}: balanced braces, parentheses and brackets", "; ".join(bal_errors[:3]))

    # Zero PS7-only constructs (raw and code-masked).
    chk.check("?" not in src, f"{label}: zero '?' characters in raw source (no PS7 ternary, ?., ?? or ??=)")
    chk.check("&&" not in src, f"{label}: zero '&&' in raw source (no PS7 pipeline chain)")
    chk.check("||" not in src, f"{label}: zero '||' in raw source (no PS7 pipeline chain)")
    chk.check("??" not in src and "?." not in src, f"{label}: zero '??' / '?.' in raw source")
    chk.check("?" not in masked, f"{label}: zero '?' tokens in masked code")
    chk.check("&&" not in masked and "||" not in masked, f"{label}: zero && / || operators in masked code")
    chk.check("::new(" not in masked, f"{label}: avoids ::new() syntax")
    chk.check(not re.search(r"(?i)-Parallel\b", masked), f"{label}: no ForEach-Object -Parallel")
    chk.check(not re.search(r"(?i)-AsHashtable\b", masked), f"{label}: no ConvertFrom-Json -AsHashtable")
    chk.check("utf8NoBOM" not in src, f"{label}: no PS6+ utf8NoBOM encoding name")
    chk.check(not re.search(r"(?i)\b(Join-String|Test-Json)\b", masked), f"{label}: no PS6/PS7-only cmdlets")

    # CLI mode surface.
    for pname in ("CheckOnly", "Apply", "Restore"):
        chk.check(f"[switch]${pname}" in src, f"{label}: param block exposes -{pname} switch")
    chk.check(src.count("$modeCount++") == 3, f"{label}: exactly three mode counters (CheckOnly, Apply, Restore)")
    chk.check("$modeCount -ne 1" in masked and "exit 2" in masked, f"{label}: rejects 0 or multiple modes with exit 2")
    chk.check("exit $exitCode" in masked, f"{label}: top-level dispatcher exits with computed code")

    # Comment-based help.
    for tag in (".SYNOPSIS", ".DESCRIPTION", ".PARAMETER CheckOnly", ".PARAMETER Apply", ".PARAMETER Restore", ".EXAMPLE", ".NOTES"):
        chk.check(tag in src, f"{label}: comment-based help contains {tag}")

    # Zero service mutations in raw text and code (strict protection invariant).
    raw_mut = find_service_mutations(src)
    code_mut = find_service_mutations(masked)
    chk.check(not raw_mut, f"{label}: zero service-mutation command tokens in raw source", ", ".join(raw_mut[:5]))
    chk.check(not code_mut, f"{label}: zero service-mutation command tokens in code", ", ".join(code_mut[:5]))
    chk.check("CurrentControlSet\\Services" not in src, f"{label}: never touches Services registry keys")
    chk.check("Remove-AppxPackage" not in src and "Get-AppxPackage" not in src, f"{label}: never removes or enumerates Appx packages")
    chk.check("-Recurse" not in src, f"{label}: no recursive file deletion")
    chk.check("C:\\Users\\" not in src, f"{label}: no hardcoded C:\\Users profile path")
    chk.check("Format-Volume" not in src and "Clear-Disk" not in src and "diskpart" not in src and "bcdedit" not in src,
              f"{label}: no disk or boot configuration commands")

    # Shared atomic UTF8 no-BOM write helper + JSON backup helper.
    funcs = extract_functions(src, masked)
    chk.check("Write-Utf8NoBomFile" in funcs, f"{label}: defines Write-Utf8NoBomFile helper")
    if "Write-Utf8NoBomFile" in funcs:
        body_raw, body_masked = funcs["Write-Utf8NoBomFile"]
        miss = missing_tokens(body_masked, ["WriteAllText", "UTF8Encoding", "$false", "Copy", "Delete", "New-Item"])
        chk.check(not miss, f"{label}: Write-Utf8NoBomFile uses atomic temp write with UTF8 no BOM", ", ".join(miss))
        chk.check("'.tmp'" in body_raw, f"{label}: Write-Utf8NoBomFile writes a .tmp temp file")
    return src, masked, funcs


# ---------------------------------------------------------------------------
# Script 1: OptimizeWin11TabletDebloat.ps1
# ---------------------------------------------------------------------------

def verify_debloat(chk: Checker) -> None:
    src, masked, funcs = check_file_and_syntax(chk, "debloat", DEBLOAT_PS1)

    # Default backup path and docs.
    backup_default = r"C:\ProgramData\CaihongDailyPolish\Win11TabletDebloat_backup.json"
    chk.check(
        re.search(r"\[string\]\$BackupPath\s*=\s*'" + re.escape(backup_default) + r"'", src) is not None,
        "debloat: -BackupPath defaults to C:\\ProgramData\\CaihongDailyPolish\\Win11TabletDebloat_backup.json",
    )
    chk.check(".PARAMETER BackupPath" in src, "debloat: help documents -BackupPath")
    for word in ("OnePlus Pad Pro", "OPD2404", "Adreno 750", "caihong", "Windows 11 ARM64",
                 "Windows Defender", "Windows Update", "Microsoft Store", "CompatTelRunner", "CEIP"):
        chk.check(word in src, f"debloat: docs mention '{word}'")
    chk.check("DisplayEnhancementService" in src and "SensrSvc" in src and "SensorService" in src,
              "debloat: docs/list mention DisplayEnhancementService, SensrSvc and SensorService")

    # --- Registry targets ---
    target_block = extract_array_block(src, masked, "RegistryTargets")
    chk.check(target_block is not None, "debloat: $script:RegistryTargets array block found")
    entries = parse_hashtable_lines(target_block or "")
    chk.check(len(entries) == 25, f"debloat: RegistryTargets contains 25 entries (found {len(entries)})")
    fields_ok = all(all(k in e for k in ("Hive", "Key", "Name", "Kind", "Value", "Purpose")) for e in entries)
    chk.check(fields_ok, "debloat: every registry target has Hive, Key, Name, Kind, Value, Purpose")
    kind_ok = all(e.get("Kind") == "DWord" for e in entries)
    chk.check(kind_ok, "debloat: every registry target is DWord")
    hive_ok = all(e.get("Hive") in ("HKLM", "HKCU") for e in entries)
    chk.check(hive_ok, "debloat: registry target hives are HKLM or HKCU only")

    target_map: Dict[Tuple[str, str, str], str] = {}
    duplicates: List[str] = []
    for e in entries:
        triple = (e.get("Hive", ""), e.get("Key", ""), e.get("Name", ""))
        if triple in target_map:
            duplicates.append("/".join(triple))
        target_map[triple] = e.get("Value", "")
    chk.check(not duplicates, "debloat: no duplicate registry target triple", ", ".join(duplicates))

    expected_targets: Dict[Tuple[str, str, str], str] = {
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced", "TaskbarDa"): "0",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Dsh", "AllowNewsAndInterests"): "0",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Windows\Windows Search", "BingSearchEnabled"): "0",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Windows\Windows Search", "DisableSearchBoxSuggestions"): "1",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\Search", "BingSearchEnabled"): "0",
        ("HKCU", r"Software\Policies\Microsoft\Windows\Explorer", "DisableSearchBoxSuggestions"): "1",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Windows\CloudContent", "DisableWindowsConsumerFeatures"): "1",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Windows\CloudContent", "DisableCloudOptimizedContent"): "1",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Windows\CloudContent", "DisableTailoredExperiencesWithDiagnosticData"): "1",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\Privacy", "TailoredExperiencesWithDiagnosticDataEnabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-310093Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-338387Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-338388Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-338389Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-338393Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-338394Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-353694Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-353696Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SubscribedContent-353698Enabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SilentInstalledAppsEnabled"): "0",
        ("HKCU", r"Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager", "SystemPaneSuggestionsEnabled"): "0",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Edge", "StartupBoostEnabled"): "0",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Edge", "BackgroundModeEnabled"): "0",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Edge", "SleepingTabsEnabled"): "1",
        ("HKLM", r"SOFTWARE\Policies\Microsoft\Edge", "SleepingTabsTimeout"): "300",
    }
    for triple, value in expected_targets.items():
        actual = target_map.get(triple)
        chk.check(actual == value, f"debloat: target {triple[0]}\\{triple[1]}\\{triple[2]} = {value}", f"got {actual!r}")

    subscribed = [(k, v) for k, v in target_map.items() if k[2].startswith("SubscribedContent-")]
    chk.check(len(subscribed) >= 8 and all(v == "0" for _, v in subscribed),
              f"debloat: all {len(subscribed)} SubscribedContent-* targets are 0")
    chk.check(any(k[2] == "SubscribedContent-338387Enabled" for k, _ in subscribed),
              "debloat: SubscribedContent-338387Enabled explicitly targeted")

    # --- Telemetry tasks ---
    task_block = extract_array_block(src, masked, "TelemetryTasks")
    chk.check(task_block is not None, "debloat: $script:TelemetryTasks array block found")
    tasks = parse_single_quoted_strings(task_block or "")
    chk.check(len(tasks) == 10, f"debloat: TelemetryTasks contains 10 tasks (found {len(tasks)})")
    chk.check(all(t.startswith("\\Microsoft\\Windows\\") for t in tasks),
              "debloat: telemetry tasks are all under \\Microsoft\\Windows\\")
    task_leaves = {t.rsplit("\\", 1)[-1] for t in tasks}
    required_leaves = {
        "Microsoft Compatibility Appraiser", "ProgramDataUpdater", "AitAgent", "Proxy",
        "Consolidator", "KernelCeipTask", "UsbCeip", "Uploader", "DmClient", "DmClientOnScenarioDownload",
    }
    chk.check(required_leaves.issubset(task_leaves),
              "debloat: all CEIP/CompatTelRunner task leaves present",
              "missing: " + ", ".join(sorted(required_leaves - task_leaves)))

    # --- Protected services ---
    protected_block = extract_array_block(src, masked, "ProtectedServices")
    chk.check(protected_block is not None, "debloat: $script:ProtectedServices array block found")
    protected = [s.lower() for s in parse_single_quoted_strings(protected_block or "")]
    required_protected = [
        "DisplayEnhancementService", "SensrSvc", "SensorService",
        "WinDefend", "SecurityHealthService", "wscsvc",
        "wuauserv", "UsoSvc", "WaaSMedicSvc",
        "InstallService", "ClipSVC", "AppXSvc", "StateRepository",
        "WinCaihongRemoteDbg", "CaihongControlCenter", "CaihongCornerGuard", "WinShengGptGuard",
    ]
    missing_protected = [s for s in required_protected if s.lower() not in protected]
    chk.check(not missing_protected, "debloat: ProtectedServices contains all required protected services", ", ".join(missing_protected))
    chk.check(len(protected) >= 17, f"debloat: ProtectedServices size {len(protected)} >= 17")

    must_block = extract_array_block(src, masked, "MustProtectServices")
    chk.check(must_block is not None, "debloat: $script:MustProtectServices array block found")
    must = [s.lower() for s in parse_single_quoted_strings(must_block or "")]
    chk.check(set(must).issubset(set(protected)), "debloat: MustProtectServices is a subset of ProtectedServices")

    target_names_lower = {k[2].lower() for k in target_map}
    protected_hits = [n for n in target_names_lower if n in protected]
    chk.check(not protected_hits, "debloat: no registry target name collides with a protected service", ", ".join(protected_hits))
    task_hits = [n.lower() for n in task_leaves if n.lower() in protected]
    chk.check(not task_hits, "debloat: no scheduled task name collides with a protected service", ", ".join(task_hits))

    # --- Required functions ---
    required_funcs = [
        "Show-Usage", "Write-Utf8NoBomFile", "Test-IsAdministrator", "Get-RegistryHiveRoot",
        "Get-RegistryValueSnapshot", "ConvertTo-RegistryValueKind", "Test-RegistryTargetCompliant",
        "Set-RegistryTargetValue", "Remove-RegistryValueIfPresent", "Get-TaskPathAndName",
        "Get-TaskSnapshot", "Test-TaskTargetCompliant", "Disable-TargetScheduledTask",
        "Test-ProtectedServiceName", "Assert-ProtectedServiceInvariants", "New-EmptyDebloatBackup",
        "Read-BackupFile", "Merge-RegistryBackupEntries", "Merge-TaskBackupEntries", "Save-BackupFile",
        "Restore-RegistryBackupEntry", "Restore-TaskBackupEntry", "Remove-CreatedEmptyRegistryKeys",
        "Invoke-CheckOnly", "Invoke-Apply", "Invoke-Restore",
    ]
    missing_funcs = [f for f in required_funcs if f not in funcs]
    chk.check(not missing_funcs, f"debloat: all {len(required_funcs)} required functions defined", ", ".join(missing_funcs))

    def body(name: str) -> Tuple[str, str]:
        return funcs.get(name, ("", ""))

    # Guard functions.
    raw_b, m_b = body("Test-ProtectedServiceName")
    miss = missing_tokens(m_b, ["ProtectedServices", "OrdinalIgnoreCase", "return $true", "return $false"])
    chk.check(not miss and "Execute" not in m_b, "debloat: Test-ProtectedServiceName matches guard list case-insensitively", ", ".join(miss))
    raw_b, m_b = body("Assert-ProtectedServiceInvariants")
    miss = missing_tokens(m_b, ["MustProtectServices", "Test-ProtectedServiceName", "RegistryTargets", "TelemetryTasks", "throw"])
    chk.check(not miss, "debloat: Assert-ProtectedServiceInvariants validates guard list and non-collision", ", ".join(miss))

    # Snapshot schema (registry).
    raw_b, m_b = body("Get-RegistryValueSnapshot")
    miss = missing_tokens(m_b, ["OpenSubKey", "GetValueKind", "DoNotExpandEnvironmentNames", "ToBase64String",
                                "KeyExisted", "Existed", "Kind", "ValueBase64", "Hive", "Key", "Name"])
    chk.check(not miss, "debloat: Get-RegistryValueSnapshot captures key existence, kind, value and binary base64", ", ".join(miss))

    # Snapshot schema (tasks).
    raw_b, m_b = body("Get-TaskSnapshot")
    miss = missing_tokens(m_b, ["Get-ScheduledTask", "TaskPath", "TaskName", "Existed", "Enabled", "State", "Path"])
    chk.check(not miss, "debloat: Get-TaskSnapshot captures existence and original enabled state", ", ".join(miss))

    # Backup object schema.
    raw_b, m_b = body("New-EmptyDebloatBackup")
    miss = missing_tokens(m_b, ["SchemaVersion", "Tool", "ToolVersion", "CreatedUtc", "UpdatedUtc", "ComputerName",
                                "BackupPath", "ProtectedServices", "RegistryValues", "ScheduledTasks"])
    chk.check(not miss, "debloat: New-EmptyDebloatBackup defines full JSON backup schema", ", ".join(miss))

    raw_b, m_b = body("Read-BackupFile")
    miss = missing_tokens(m_b, ["ConvertFrom-Json", "ReadAllText", "Test-Path", "throw"])
    chk.check(not miss, "debloat: Read-BackupFile parses existing JSON and refuses corrupt backups", ", ".join(miss))

    raw_b, m_b = body("Save-BackupFile")
    miss = missing_tokens(m_b, ["ConvertTo-Json", "-Depth", "Write-Utf8NoBomFile"])
    chk.check(not miss, "debloat: Save-BackupFile serializes JSON with depth and atomic UTF8 write", ", ".join(miss))

    # Merge semantics.
    raw_b, m_b = body("Merge-RegistryBackupEntries")
    miss = missing_tokens(m_b, ["ContainsKey", "Hive", "Key", "Name", "Existing", "Captured"])
    chk.check(not miss, "debloat: Merge-RegistryBackupEntries preserves first-run original entries", ", ".join(miss))
    raw_b, m_b = body("Merge-TaskBackupEntries")
    miss = missing_tokens(m_b, ["ContainsKey", "Path", "Existing", "Captured"])
    chk.check(not miss, "debloat: Merge-TaskBackupEntries preserves first-run original task entries", ", ".join(miss))

    # Apply ordering: capture -> save backup -> write registry -> disable tasks -> read-back verify.
    raw_b, m_b = body("Invoke-Apply")
    apply_required = [
        "Test-IsAdministrator", "Assert-ProtectedServiceInvariants", "Read-BackupFile",
        "Get-RegistryValueSnapshot", "Get-TaskSnapshot", "Merge-RegistryBackupEntries",
        "Merge-TaskBackupEntries", "Save-BackupFile", "Set-RegistryTargetValue",
        "Disable-TargetScheduledTask", "Test-RegistryTargetCompliant", "Test-TaskTargetCompliant",
        "existingBackup.RegistryValues", "existingBackup.ScheduledTasks",
    ]
    miss = missing_tokens(m_b, apply_required)
    chk.check(not miss, "debloat: Invoke-Apply contains backup, merge, apply and verification calls", ", ".join(miss))
    idx_snap_reg = m_b.find("Get-RegistryValueSnapshot")
    idx_snap_task = m_b.find("Get-TaskSnapshot")
    idx_save = m_b.find("Save-BackupFile")
    idx_set_reg = m_b.find("Set-RegistryTargetValue")
    idx_disable_task = m_b.find("Disable-TargetScheduledTask")
    chk.check(
        idx_snap_reg != -1 and idx_snap_task != -1 and idx_save != -1 and idx_set_reg != -1 and idx_disable_task != -1
        and idx_snap_reg < idx_save and idx_snap_task < idx_save,
        "debloat: Invoke-Apply captures registry+task snapshots BEFORE saving backup",
    )
    chk.check(
        idx_save < idx_set_reg and idx_save < idx_disable_task,
        "debloat: Invoke-Apply saves JSON backup BEFORE first registry/task modification",
    )
    chk.check(
        m_b.rfind("Test-RegistryTargetCompliant") > idx_set_reg,
        "debloat: Invoke-Apply verifies registry write by read-back after Set-RegistryTargetValue",
    )
    chk.check(
        m_b.rfind("Test-TaskTargetCompliant") > idx_disable_task,
        "debloat: Invoke-Apply verifies task disable by read-back after Disable-TargetScheduledTask",
    )
    chk.check("[BACKUP]" in raw_b and "[PROTECTED]" in raw_b and "[RESULT]" in raw_b,
              "debloat: Invoke-Apply reports backup, protection and result lines")

    # CheckOnly read-only audit.
    raw_b, m_b = body("Invoke-CheckOnly")
    miss = missing_tokens(m_b, ["Assert-ProtectedServiceInvariants", "Get-RegistryValueSnapshot",
                                "Get-TaskSnapshot", "Test-RegistryTargetCompliant"])
    chk.check(not miss, "debloat: Invoke-CheckOnly audits registry, tasks and protection invariants", ", ".join(miss))
    forbidden_checkonly = ["Save-BackupFile", "Set-RegistryTargetValue", "Disable-TargetScheduledTask",
                           "Write-Utf8NoBomFile", "New-Item", "Remove-Item", "SetValue",
                           "CreateSubKey", "DeleteValue", "DeleteSubKey", "Merge-RegistryBackupEntries"]
    present_forbidden = [t for t in forbidden_checkonly if t in m_b]
    chk.check(not present_forbidden, "debloat: Invoke-CheckOnly performs zero writes", ", ".join(present_forbidden))
    chk.check("[PROTECTED]" in raw_b and "[SUMMARY]" in raw_b and "return 0" in m_b and "return 1" in m_b,
              "debloat: Invoke-CheckOnly reports protection/summary and returns 0/1")

    # Restore path.
    raw_b, m_b = body("Invoke-Restore")
    miss = missing_tokens(m_b, ["Test-IsAdministrator", "Assert-ProtectedServiceInvariants", "Test-Path",
                                "Read-BackupFile", "Restore-RegistryBackupEntry",
                                "Remove-CreatedEmptyRegistryKeys", "Restore-TaskBackupEntry"])
    chk.check(not miss, "debloat: Invoke-Restore restores registry, cleanup keys and task states", ", ".join(miss))
    chk.check("Backup file not found" in raw_b, "debloat: Invoke-Restore fails clearly when backup is missing")

    raw_b, m_b = body("Restore-RegistryBackupEntry")
    miss = missing_tokens(m_b, ["Existed", "Remove-RegistryValueIfPresent", "ConvertTo-RegistryValueKind",
                                "FromBase64String", "SetValue", "CreateSubKey", "ValueBase64"])
    chk.check(not miss, "debloat: Restore-RegistryBackupEntry restores exact kinds/values and removes new values", ", ".join(miss))
    raw_b, m_b = body("Remove-RegistryValueIfPresent")
    miss = missing_tokens(m_b, ["OpenSubKey", "DeleteValue"])
    chk.check(not miss, "debloat: Remove-RegistryValueIfPresent deletes values that did not exist before", ", ".join(miss))
    raw_b, m_b = body("Remove-CreatedEmptyRegistryKeys")
    miss = missing_tokens(m_b, ["KeyExisted", "DeleteSubKey", "OpenSubKey"])
    chk.check(not miss, "debloat: Remove-CreatedEmptyRegistryKeys removes policy keys created by -Apply", ", ".join(miss))

    raw_b, m_b = body("Restore-TaskBackupEntry")
    miss = missing_tokens(m_b, ["Get-ScheduledTask", "Enable-ScheduledTask", "Disable-ScheduledTask", "Enabled", "TaskPath", "TaskName"])
    chk.check(not miss, "debloat: Restore-TaskBackupEntry re-enables originally enabled tasks", ", ".join(miss))


# ---------------------------------------------------------------------------
# Script 2: Configure4K60Players.ps1
# ---------------------------------------------------------------------------

def verify_players(chk: Checker) -> None:
    src, masked, funcs = check_file_and_syntax(chk, "4k60", PLAYERS_PS1)

    backup_default = r"C:\ProgramData\CaihongDailyPolish\4K60Players_backup.json"
    chk.check(
        re.search(r"\[string\]\$BackupPath\s*=\s*'" + re.escape(backup_default) + r"'", src) is not None,
        "4k60: -BackupPath defaults to C:\\ProgramData\\CaihongDailyPolish\\4K60Players_backup.json",
    )
    chk.check(".PARAMETER BackupPath" in src and ".PARAMETER MpvConfigPath" in src,
              "4k60: help documents -BackupPath and -MpvConfigPath")
    chk.check(re.search(r"\[string\]\$MpvConfigPath\s*=", src) is not None,
              "4k60: param block exposes [string]$MpvConfigPath")

    # Default mpv.conf path: %APPDATA%\mpv\mpv.conf
    chk.check("$env:APPDATA" in src, "4k60: uses $env:APPDATA for default mpv.conf base")
    chk.check("'mpv\\mpv.conf'" in src, "4k60: joins mpv\\mpv.conf child path")
    chk.check("Join-Path" in masked, "4k60: builds default mpv.conf path with Join-Path")
    chk.check("%APPDATA%\\mpv\\mpv.conf" in src, "4k60: docs mention %APPDATA%\\mpv\\mpv.conf")
    chk.check("GetFolderPath('ApplicationData')" in src, "4k60: falls back to ApplicationData folder if APPDATA is unset")

    for word in ("Adreno 750", "QcomIris", "144 Hz", "zero-copy", "AV1", "HEVC", "VP9", "H264",
                 "mpv.conf", "HardwareAccelerationModeEnabled", "4K60", "Transforms\\Preferred",
                 "WinQcomIrisMft", "PotPlayer", "PotPlayerMini64", "IntDXVAUseMode",
                 "DisplayEnhancementService", "EnableRuntimeIfpc", "TrustedInstaller"):
        chk.check(word in src, f"4k60: docs mention '{word}'")
    chk.check("$script:ToolVersion = '1.1.0'" in src, "4k60: ToolVersion bumped to 1.1.0")
    chk.check("managed by Configure4K60Players.ps1 v1.1.0" in src, "4k60: mpv.conf header carries v1.1.0")
    chk.check("$script:SchemaVersion = 2" in src, "4k60: backup SchemaVersion is 2")

    # --- mpv.conf directives ---
    line_block = extract_array_block(src, masked, "MpvConfigLines")
    chk.check(line_block is not None, "4k60: $script:MpvConfigLines array block found")
    lines = parse_single_quoted_strings(line_block or "")
    chk.check(len(lines) >= 13, f"4k60: MpvConfigLines has {len(lines)} entries (>= 13)")
    comments = [ln for ln in lines if ln.strip().startswith("#")]
    chk.check(len(comments) >= 2, f"4k60: MpvConfigLines includes header comments ({len(comments)})")
    comment_text = "\n".join(comments)
    for token in ("Adreno 750", "QcomIris", "144 Hz", "zero-copy"):
        chk.check(token in comment_text, f"4k60: mpv.conf header comment mentions '{token}'")

    directives: List[Tuple[str, str]] = []
    bad_syntax = [ln for ln in lines if ln.strip() and not ln.strip().startswith("#") and not re.match(r"^[a-z0-9-]+=\S+$", ln.strip())]
    chk.check(not bad_syntax, "4k60: every mpv.conf directive matches key=value with no spaces", "; ".join(bad_syntax[:3]))
    for ln in lines:
        s = ln.strip()
        if not s or s.startswith("#"):
            continue
        if "=" in s:
            k, v = s.split("=", 1)
            directives.append((k, v))

    required_directives: Dict[str, str] = {
        "vo": "gpu-next",
        "gpu-api": "d3d11",
        "hwdec": "d3d11va",
        "hwdec-codecs": "all",
        "video-sync": "display-resample",
        "interpolation": "yes",
        "tscale": "oversample",
        "d3d11-output-csp": "auto",
        "tone-mapping": "bt.2446a",
        "cache": "yes",
        "demuxer-max-bytes": "256MiB",
        "ytdl-format": "bestvideo[height<=2160]+bestaudio/best",
    }
    allowed_keys = set(required_directives.keys()) | {"demuxer-max-back-bytes"}
    key_counts: Dict[str, int] = {}
    key_values: Dict[str, str] = {}
    for k, v in directives:
        key_counts[k] = key_counts.get(k, 0) + 1
        key_values[k] = v

    for key, expected in required_directives.items():
        actual = key_values.get(key)
        chk.check(actual == expected and key_counts.get(key) == 1,
                  f"4k60: mpv directive '{key}={expected}' present exactly once", f"got {actual!r} x{key_counts.get(key, 0)}")
    chk.check(key_values.get("demuxer-max-back-bytes") == "128MiB",
              "4k60: supplementary demuxer-max-back-bytes=128MiB present")
    unexpected_keys = [k for k in key_counts if k not in allowed_keys]
    chk.check(not unexpected_keys, "4k60: no unexpected mpv directive keys", ", ".join(unexpected_keys))
    dup_keys = [k for k, c in key_counts.items() if c > 1]
    chk.check(not dup_keys, "4k60: no duplicate mpv directive keys", ", ".join(dup_keys))
    ytdl_val = key_values.get("ytdl-format", "")
    chk.check(ytdl_val.count("[") == 1 and ytdl_val.count("]") == 1 and ytdl_val.count("+") == 1,
              "4k60: ytdl-format selector brackets and '+' are balanced")
    chk.check(all(len(v) > 0 and " " not in v for _, v in directives),
              "4k60: no whitespace inside mpv directive values")

    # --- Zero-copy env var definitions ---
    env_block = extract_array_block(src, masked, "ZeroCopyEnvVars")
    chk.check(env_block is not None, "4k60: $script:ZeroCopyEnvVars array block found")
    env_entries = parse_hashtable_lines(env_block or "")
    chk.check(len(env_entries) == 3, f"4k60: ZeroCopyEnvVars contains 3 entries (found {len(env_entries)})")
    env_map = {e.get("Name", ""): e.get("Expected", "") for e in env_entries}
    required_env = {
        "ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE": "1",
        "ADRENO_D3D11_VIDEO_ZC": "1",
        "ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA": "1",
    }
    for name, expected in required_env.items():
        chk.check(env_map.get(name) == expected, f"4k60: audit expects {name}=1", f"got {env_map.get(name)!r}")
    chk.check(all(e.get("Purpose", "").strip() for e in env_entries), "4k60: every audited env var has a Purpose")

    # --- Edge policy definition ---
    m_key = re.search(r"\$script:EdgePolicyKey\s*=\s*'([^']*)'", src)
    m_name = re.search(r"\$script:EdgePolicyName\s*=\s*'([^']*)'", src)
    m_exp = re.search(r"\$script:EdgePolicyExpected\s*=\s*(\d+)", src)
    chk.check(m_key is not None and m_key.group(1) == r"SOFTWARE\Policies\Microsoft\Edge",
              "4k60: Edge policy key is HKLM SOFTWARE\\Policies\\Microsoft\\Edge")
    chk.check(m_name is not None and m_name.group(1) == "HardwareAccelerationModeEnabled",
              "4k60: Edge policy name is HardwareAccelerationModeEnabled")
    chk.check(m_exp is not None and m_exp.group(1) == "1",
              "4k60: Edge policy expected value is 1")

    # --- Required functions ---
    required_funcs = [
        "Show-Usage", "Test-IsAdministrator", "Test-AccessDeniedException",
        "Assert-ProtectedInvariants", "Write-Utf8NoBomFile", "Get-Utf8TextFile",
        "Get-BytesSha256", "Get-MpvGeneratedContent", "Get-MpvRequiredDirectives",
        "Get-MpvConfigSnapshot", "New-EmptyPlayerBackup", "Read-PlayerBackupFile",
        "Save-PlayerBackup", "Write-MpvConfigFile", "Restore-MpvConfigFromBackup",
        "Get-RegistryHiveRoot", "Get-RegistryValueSnapshot", "Get-RegistryDwordValue",
        "Get-RegistryDefaultString", "ConvertTo-RegistryValueKind",
        "Test-RegistryTargetCompliant", "Set-RegistryTargetValue",
        "Remove-RegistryValueIfPresent", "Merge-RegistryBackupEntries",
        "Restore-RegistryBackupEntry", "Remove-CreatedEmptyRegistryKeys",
        "Test-PotPlayerInstalled", "Get-PeMachine", "Show-MfPreferredAudit",
        "Show-MfRegistrationAudit", "Show-PotPlayerAudit", "Get-ZeroCopyAudit",
        "Show-ZeroCopyAudit", "Get-MpvFileStatus", "Invoke-CheckOnly",
        "Invoke-Apply", "Invoke-Restore",
    ]
    missing_funcs = [f for f in required_funcs if f not in funcs]
    chk.check(not missing_funcs, f"4k60: all {len(required_funcs)} required functions defined", ", ".join(missing_funcs))

    def body(name: str) -> Tuple[str, str]:
        return funcs.get(name, ("", ""))

    # --- Preferred decoder / MF transform definitions ---
    dec_block = extract_array_block(src, masked, "PreferredDecoders")
    chk.check(dec_block is not None, "4k60: $script:PreferredDecoders array block found")
    dec_entries = parse_hashtable_lines(dec_block or "")
    chk.check(len(dec_entries) == 4, f"4k60: PreferredDecoders contains 4 codecs (found {len(dec_entries)})")
    dec_map = {e.get("Codec", ""): e.get("SubtypeGuid", "") for e in dec_entries}
    required_subtypes = {
        "H264": "{34363248-0000-0010-8000-00AA00389B71}",
        "HEVC": "{43564548-0000-0010-8000-00AA00389B71}",
        "VP9": "{30395056-0000-0010-8000-00AA00389B71}",
        "AV1": "{31305641-0000-0010-8000-00AA00389B71}",
    }
    for codec, guid in required_subtypes.items():
        chk.check(dec_map.get(codec) == guid, f"4k60: PreferredDecoders {codec} subtype GUID exact", f"got {dec_map.get(codec)!r}")

    views_block = extract_array_block(src, masked, "PreferredViews")
    chk.check(views_block is not None, "4k60: $script:PreferredViews array block found")
    view_entries = parse_hashtable_lines(views_block or "")
    chk.check(len(view_entries) == 3, f"4k60: PreferredViews contains 3 registry views (found {len(view_entries)})")
    view_keys = {e.get("Key", "") for e in view_entries}
    required_views = {
        r"SOFTWARE\Classes\MediaFoundation\Transforms\Preferred",
        r"SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred",
        r"SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred",
    }
    chk.check(view_keys == required_views, "4k60: PreferredViews covers native + both WOW64 Transforms\\Preferred views",
              ", ".join(sorted(required_views - view_keys)))

    chk.check("$script:QcomIrisDecoderClsid = '{7A85501D-3C14-4F90-B217-5348454E4701}'" in src,
              "4k60: QcomIris decoder CLSID constant matches MFT driver")
    chk.check("$script:QcomIrisDecoderFriendlyName = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder'" in src,
              "4k60: QcomIris decoder friendly name constant matches MFT driver")

    # --- Guarded registry targets (17 entries) ---
    target_block = extract_array_block(src, masked, "RegistryTargets")
    chk.check(target_block is not None, "4k60: $script:RegistryTargets array block found")
    entries = parse_hashtable_lines(target_block or "")
    chk.check(len(entries) == 17, f"4k60: RegistryTargets contains 17 entries (found {len(entries)})")
    fields_ok = all(all(k in e for k in ("Group", "Hive", "Key", "Name", "Kind", "Value", "Purpose")) for e in entries)
    chk.check(fields_ok, "4k60: every registry target has Group, Hive, Key, Name, Kind, Value, Purpose")
    hive_ok = all(e.get("Hive") in ("HKLM", "HKCU") for e in entries)
    chk.check(hive_ok, "4k60: registry target hives are HKLM or HKCU only")
    kind_ok = all(e.get("Kind") in ("DWord", "String") for e in entries)
    chk.check(kind_ok, "4k60: registry target kinds are DWord or String only")

    target_map: Dict[Tuple[str, str, str], Dict[str, str]] = {}
    duplicates: List[str] = []
    for e in entries:
        triple = (e.get("Hive", ""), e.get("Key", ""), e.get("Name", ""))
        if triple in target_map:
            duplicates.append("/".join(triple))
        target_map[triple] = e
    chk.check(not duplicates, "4k60: no duplicate registry target triple", ", ".join(duplicates))

    preferred_value = ("Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder, "
                       "{7A85501D-3C14-4F90-B217-5348454E4701}")
    for view in sorted(required_views):
        short_view = view.replace("SOFTWARE\\", "", 1)
        for codec, guid in required_subtypes.items():
            e = target_map.get(("HKLM", view, guid))
            ok = (e is not None and e.get("Group") == "MfPreferred" and e.get("Kind") == "String"
                  and e.get("Value") == preferred_value)
            chk.check(ok, f"4k60: MF preferred {codec} target in {short_view}", f"got {e!r}")

    edge_e = target_map.get(("HKLM", r"SOFTWARE\Policies\Microsoft\Edge", "HardwareAccelerationModeEnabled"))
    chk.check(edge_e is not None and edge_e.get("Group") == "EdgePolicy" and edge_e.get("Kind") == "DWord"
              and edge_e.get("Value") == "1",
              "4k60: Edge GPU policy target HardwareAccelerationModeEnabled DWORD=1 present")

    pp_required = ["IntDXVAUseMode", "IntDXVAVP9", "IntDXVAMPEG4", "IntDXVAFFmpeg"]
    for pp_name in pp_required:
        e = target_map.get(("HKCU", r"Software\Daum\PotPlayerMini64\Settings", pp_name))
        ok = (e is not None and e.get("Group") == "PotPlayer" and e.get("Kind") == "DWord"
              and e.get("Value") == "1")
        chk.check(ok, f"4k60: PotPlayer target {pp_name} DWORD=1 present under HKCU PotPlayerMini64 Settings", f"got {e!r}")

    # --- Protection invariants ---
    guarded_block = extract_array_block(src, masked, "ForbiddenTargetNames")
    chk.check(guarded_block is not None, "4k60: $script:ForbiddenTargetNames array block found")
    guarded = [s.lower() for s in parse_single_quoted_strings(guarded_block or "")]
    for name in ("EnableRuntimeIfpc", "DisplayEnhancementService"):
        chk.check(name.lower() in guarded, f"4k60: ForbiddenTargetNames guards {name}")

    names_lower = [e.get("Name", "").lower() for e in entries]
    keys_lower = [e.get("Key", "").lower() for e in entries]
    for bad in ("enableruntimeifpc", "displayenhancementservice"):
        chk.check(all(bad not in n for n in names_lower), f"4k60: no registry target name mentions '{bad}'")
        chk.check(all(bad not in k for k in keys_lower), f"4k60: no registry target key mentions '{bad}'")
    chk.check(all("currentcontrolset" not in k and "\\services\\" not in k for k in keys_lower),
              "4k60: no registry target uses service control keys")
    chk.check(all(n not in ("type", "start", "imagepath") for n in names_lower),
              "4k60: no registry target looks like a service configuration value")

    raw_b, m_b = body("Assert-ProtectedInvariants")
    miss = missing_tokens(m_b, ["ForbiddenTargetNames", "RegistryTargets", "IndexOf", "throw", "OrdinalIgnoreCase"])
    miss += missing_tokens(raw_b, ["EnableRuntimeIfpc", "DisplayEnhancementService", "CurrentControlSet"])
    chk.check(not miss, "4k60: Assert-ProtectedInvariants blocks DisplayEnhancementService, EnableRuntimeIfpc and service keys", ", ".join(miss))
    chk.check("EnableRuntimeIfpc" in raw_b and "DisplayEnhancementService" in raw_b,
              "4k60: Assert-ProtectedInvariants literally names both protected targets")

    # --- Registry write helpers (only place writes are allowed) ---
    for tok in ("Set-ItemProperty", "New-ItemProperty", "Remove-ItemProperty"):
        chk.check(tok not in masked, f"4k60: script contains no registry cmdlet '{tok}'")
    chk.check("OpenSubKey" in masked and "CreateSubKey" in masked and "SetValue" in masked,
              "4k60: registry access uses .NET OpenSubKey/CreateSubKey/SetValue APIs")

    write_helpers = ["Set-RegistryTargetValue", "Remove-RegistryValueIfPresent",
                     "Restore-RegistryBackupEntry", "Remove-CreatedEmptyRegistryKeys"]
    for fn in write_helpers:
        raw_h, m_h = body(fn)
        chk.check(bool(m_h.strip()), f"4k60: write helper {fn} defined non-empty")
    non_helpers = [name for name in funcs if name not in write_helpers]
    leaked = []
    for name in non_helpers:
        _, m_h = funcs[name]
        for tok in ("CreateSubKey", "SetValue", "DeleteValue", "DeleteSubKey"):
            if tok in m_h:
                leaked.append(f"{name}:{tok}")
    chk.check(not leaked, "4k60: registry write tokens appear only inside write helpers", ", ".join(leaked))

    raw_b, m_b = body("Get-RegistryHiveRoot")
    miss = missing_tokens(m_b, ["LocalMachine", "CurrentUser", "throw", "ToUpperInvariant"])
    miss += missing_tokens(raw_b, ["HKLM", "HKCU"])
    chk.check(not miss, "4k60: Get-RegistryHiveRoot maps HKLM/HKCU to .NET registry roots", ", ".join(miss))

    raw_b, m_b = body("Get-RegistryValueSnapshot")
    miss = missing_tokens(m_b, ["OpenSubKey", "GetValueKind", "DoNotExpandEnvironmentNames", "ToBase64String",
                                "KeyExisted", "Existed", "Kind", "ValueBase64", "Hive", "Key", "Name"])
    chk.check(not miss, "4k60: Get-RegistryValueSnapshot captures key existence, kind, value and binary base64", ", ".join(miss))

    raw_b, m_b = body("Get-RegistryDwordValue")
    miss = missing_tokens(m_b, ["OpenSubKey", "GetValueKind", "GetValue", "DoNotExpandEnvironmentNames", "DWord"])
    chk.check(not miss, "4k60: Get-RegistryDwordValue reads policy value read-only", ", ".join(miss))

    raw_b, m_b = body("Get-RegistryDefaultString")
    miss = missing_tokens(m_b, ["Get-RegistryValueSnapshot", "Existed", "Value"])
    chk.check(not miss, "4k60: Get-RegistryDefaultString reads COM InprocServer32 default values", ", ".join(miss))

    raw_b, m_b = body("Test-RegistryTargetCompliant")
    miss = missing_tokens(m_b, ["Get-RegistryValueSnapshot", "Existed", "Kind", "Value", "Ordinal"])
    miss += missing_tokens(raw_b, ["DWord"])
    chk.check(not miss, "4k60: Test-RegistryTargetCompliant compares snapshot kind/value for idempotency", ", ".join(miss))

    raw_b, m_b = body("Set-RegistryTargetValue")
    miss = missing_tokens(m_b, ["Get-RegistryHiveRoot", "CreateSubKey", "SetValue", "RegistryValueKind", "DWord", "String"])
    chk.check(not miss, "4k60: Set-RegistryTargetValue writes DWord/String values via .NET", ", ".join(miss))

    raw_b, m_b = body("Remove-RegistryValueIfPresent")
    miss = missing_tokens(m_b, ["OpenSubKey", "DeleteValue"])
    chk.check(not miss, "4k60: Remove-RegistryValueIfPresent deletes values that did not exist before", ", ".join(miss))

    raw_b, m_b = body("Restore-RegistryBackupEntry")
    miss = missing_tokens(m_b, ["Existed", "Remove-RegistryValueIfPresent", "ConvertTo-RegistryValueKind",
                                "FromBase64String", "SetValue", "CreateSubKey", "ValueBase64"])
    miss += missing_tokens(raw_b, ["AlreadyAbsent", "AlreadyOriginal"])
    chk.check(not miss, "4k60: Restore-RegistryBackupEntry restores exact kinds/values, is idempotent and removes new values", ", ".join(miss))

    raw_b, m_b = body("Remove-CreatedEmptyRegistryKeys")
    miss = missing_tokens(m_b, ["KeyExisted", "DeleteSubKey", "OpenSubKey"])
    chk.check(not miss, "4k60: Remove-CreatedEmptyRegistryKeys removes keys created by -Apply", ", ".join(miss))

    raw_b, m_b = body("Merge-RegistryBackupEntries")
    miss = missing_tokens(m_b, ["ContainsKey", "Hive", "Key", "Name", "Existing", "Captured"])
    chk.check(not miss, "4k60: Merge-RegistryBackupEntries preserves first-run original registry entries", ", ".join(miss))

    raw_b, m_b = body("Test-IsAdministrator")
    miss = missing_tokens(m_b, ["WindowsIdentity", "WindowsPrincipal", "Administrator"])
    chk.check(not miss, "4k60: Test-IsAdministrator checks elevation for HKLM writes", ", ".join(miss))

    raw_b, m_b = body("Test-AccessDeniedException")
    miss = missing_tokens(m_b, ["UnauthorizedAccessException", "SecurityException", "InnerException"])
    chk.check(not miss, "4k60: Test-AccessDeniedException detects protected-key ACL denials", ", ".join(miss))

    raw_b, m_b = body("Test-PotPlayerInstalled")
    miss = missing_tokens(m_b, ["PotPlayerBaseKey", "KeyExisted", "Get-RegistryValueSnapshot"])
    chk.check(not miss, "4k60: Test-PotPlayerInstalled detects PotPlayer read-only without creating its key", ", ".join(miss))

    # --- MF preferred + MFT registration diagnostics ---
    raw_b, m_b = body("Show-MfPreferredAudit")
    miss = missing_tokens(m_b, ["PreferredDecoders", "PreferredViews", "Get-RegistryValueSnapshot",
                                "QcomIrisDecoderClsid", "QcomIrisDecoderFriendlyName", "return $issues"])
    miss += missing_tokens(raw_b, ["[PASS]", "[WARN]", "Hint:"])
    chk.check(not miss, "4k60: Show-MfPreferredAudit checks H.264/HEVC/VP9/AV1 preferred MFT values per view", ", ".join(miss))
    chk.check("MF-PREF" in raw_b, "4k60: MF preferred audit lines are tagged [MF-PREF]")

    raw_b, m_b = body("Get-PeMachine")
    miss = missing_tokens(m_b, ["BinaryReader", "0x5A4D", "0x00004550", "0xAA64", "0x014C"])
    miss += missing_tokens(raw_b, ["ARM64", "x86"])
    chk.check(not miss, "4k60: Get-PeMachine inspects PE headers for ARM64/x86 architecture", ", ".join(miss))

    raw_b, m_b = body("Show-MfRegistrationAudit")
    miss = missing_tokens(m_b, ["Get-PeMachine", "QcomIrisClsidNativeKey", "QcomIrisClsidWow64Key",
                                "QcomIrisDecoderTransformKey", "QcomIrisDecoderCategoryKey",
                                "Get-RegistryDefaultString", "Get-RegistryDwordValue", "return $issues"])
    miss += missing_tokens(raw_b, ["WinQcomIrisMft.dll", "WinQcomIrisMft_x86.dll", "InprocServer32",
                                   "ThreadingModel", "MFTFlags", "[PASS]", "[WARN]", "Hint:"])
    chk.check(not miss, "4k60: Show-MfRegistrationAudit checks DLLs, COM CLSID, transform, MFTFlags and category", ", ".join(miss))

    raw_b, m_b = body("Show-PotPlayerAudit")
    miss = missing_tokens(m_b, ["Test-PotPlayerInstalled", "RegistryTargets", "Test-RegistryTargetCompliant",
                                "Get-RegistryValueSnapshot", "return $issues"])
    miss += missing_tokens(raw_b, ["PotPlayer", "[PASS]", "[WARN]", "[SKIP]", "Hint:"])
    chk.check(not miss, "4k60: Show-PotPlayerAudit audits PotPlayer settings only when installed", ", ".join(miss))

    raw_b, m_b = body("Get-ZeroCopyAudit")
    miss = missing_tokens(m_b, ["ZeroCopyEnvVars", "GetEnvironmentVariable", "Get-RegistryDwordValue",
                                "EdgePolicyKey", "EdgePolicyName", "EdgePolicyExpected"])
    chk.check(not miss, "4k60: Get-ZeroCopyAudit evaluates env vars and Edge policy", ", ".join(miss))
    for scope in ("'Process'", "'User'", "'Machine'"):
        chk.check(scope in raw_b, f"4k60: env audit reads {scope} scope via GetEnvironmentVariable")
    chk.check("[Environment]::GetEnvironmentVariable" in raw_b, "4k60: env audit uses .NET GetEnvironmentVariable")

    raw_b, m_b = body("Show-ZeroCopyAudit")
    chk.check("Get-ZeroCopyAudit" in m_b and "[PASS]" in raw_b and "[WARN]" in raw_b and "Hint:" in raw_b,
              "4k60: Show-ZeroCopyAudit reports PASS/WARN with remediation hints")
    chk.check("return $issues" in m_b, "4k60: Show-ZeroCopyAudit returns advisory issue count")

    # mpv.conf snapshot, backup, write, restore chain.
    raw_b, m_b = body("Get-MpvConfigSnapshot")
    miss = missing_tokens(m_b, ["Existed", "DirectoryExisted", "OriginalBase64", "OriginalSha256",
                                "OriginalLength", "ReadAllBytes", "ToBase64String", "Get-BytesSha256", "Test-Path"])
    chk.check(not miss, "4k60: Get-MpvConfigSnapshot captures byte-exact original mpv.conf with SHA-256", ", ".join(miss))

    raw_b, m_b = body("New-EmptyPlayerBackup")
    miss = missing_tokens(m_b, ["SchemaVersion", "Tool", "ToolVersion", "CreatedUtc", "UpdatedUtc",
                                "ComputerName", "BackupPath", "MpvConfig", "RegistryValues", "GeneratedSha256"])
    chk.check(not miss, "4k60: New-EmptyPlayerBackup defines full JSON backup schema including RegistryValues", ", ".join(miss))

    raw_b, m_b = body("Read-PlayerBackupFile")
    miss = missing_tokens(m_b, ["ConvertFrom-Json", "Get-Utf8TextFile", "Test-Path", "throw"])
    chk.check(not miss, "4k60: Read-PlayerBackupFile parses existing JSON and refuses corrupt backups", ", ".join(miss))

    raw_b, m_b = body("Save-PlayerBackup")
    miss = missing_tokens(m_b, ["ConvertTo-Json", "-Depth", "Write-Utf8NoBomFile"])
    chk.check(not miss, "4k60: Save-PlayerBackup serializes JSON with atomic UTF8 no-BOM write", ", ".join(miss))

    raw_b, m_b = body("Write-MpvConfigFile")
    miss = missing_tokens(m_b, ["Get-MpvGeneratedContent", "Write-Utf8NoBomFile", "New-Item", "Get-Utf8TextFile", "throw"])
    chk.check(not miss, "4k60: Write-MpvConfigFile writes mpv.conf and verifies read-back", ", ".join(miss))

    raw_b, m_b = body("Restore-MpvConfigFromBackup")
    miss = missing_tokens(m_b, ["MpvConfig", "Existed", "FromBase64String", "WriteAllBytes", "Get-BytesSha256",
                                "DirectoryExisted", "Remove-Item", "OriginalSha256", "ReadAllBytes", "throw"])
    chk.check(not miss, "4k60: Restore-MpvConfigFromBackup restores exact bytes or removes created file and empty folder", ", ".join(miss))

    raw_b, m_b = body("Invoke-Apply")
    apply_required = ["Test-IsAdministrator", "Assert-ProtectedInvariants", "Read-PlayerBackupFile",
                      "Get-MpvConfigSnapshot", "Get-RegistryValueSnapshot", "Merge-RegistryBackupEntries",
                      "Save-PlayerBackup", "Write-MpvConfigFile", "Test-RegistryTargetCompliant",
                      "Set-RegistryTargetValue", "Show-ZeroCopyAudit", "existingBackup.MpvConfig",
                      "existingBackup.RegistryValues", "preserved", "Test-PotPlayerInstalled",
                      "Test-AccessDeniedException"]
    miss = missing_tokens(m_b, apply_required) + missing_tokens(raw_b, ["[DENIED]", "registry_denied"])
    chk.check(not miss, "4k60: Invoke-Apply contains backup, merge, apply, denied-key handling and audit calls", ", ".join(miss))
    idx_read = m_b.find("Read-PlayerBackupFile")
    idx_mpv_snap = m_b.find("Get-MpvConfigSnapshot")
    idx_reg_snap = m_b.find("Get-RegistryValueSnapshot")
    idx_merge = m_b.find("Merge-RegistryBackupEntries")
    idx_save = m_b.find("Save-PlayerBackup")
    idx_write = m_b.find("Write-MpvConfigFile")
    idx_compliant = m_b.find("Test-RegistryTargetCompliant")
    idx_set = m_b.find("Set-RegistryTargetValue")
    idx_audit = m_b.find("Show-ZeroCopyAudit")
    all_idx = [idx_read, idx_mpv_snap, idx_reg_snap, idx_merge, idx_save, idx_write,
               idx_compliant, idx_set, idx_audit]
    chk.check(
        all(i != -1 for i in all_idx)
        and idx_read < idx_mpv_snap and idx_read < idx_reg_snap
        and idx_mpv_snap < idx_save and idx_reg_snap < idx_save and idx_merge < idx_save
        and idx_save < idx_write and idx_write < idx_set and idx_compliant < idx_set
        and idx_set < idx_audit,
        "4k60: Invoke-Apply order is read backup -> snapshot mpv+registry -> merge -> save JSON -> write mpv -> apply registry -> audit",
    )
    chk.check(
        idx_compliant != -1 and idx_compliant < idx_set,
        "4k60: Invoke-Apply checks idempotent compliance before writing any registry target",
    )
    chk.check(
        "preserved = $true" in m_b,
        "4k60: Invoke-Apply preserves existing first-run MpvConfig backup across repeated -Apply",
    )
    chk.check(
        "Administrator privileges are required" in raw_b and "return 1" in m_b,
        "4k60: Invoke-Apply refuses non-elevated execution before any write",
    )
    chk.check("[BACKUP]" in raw_b and "[MPV]" in raw_b and "[RESULT]" in raw_b
              and "[CHANGED]" in raw_b and "[OK]" in raw_b,
              "4k60: Invoke-Apply reports backup, mpv, changed/ok and result lines")

    raw_b, m_b = body("Invoke-CheckOnly")
    miss = missing_tokens(m_b, ["Assert-ProtectedInvariants", "Get-MpvFileStatus", "Get-MpvRequiredDirectives",
                                "Show-MfPreferredAudit", "Show-MfRegistrationAudit",
                                "Show-PotPlayerAudit", "Show-ZeroCopyAudit"])
    chk.check(not miss, "4k60: Invoke-CheckOnly audits mpv.conf, MF preferred decoders, QcomIris MFT, PotPlayer and zero-copy", ", ".join(miss))
    forbidden_checkonly = ["Write-MpvConfigFile", "Save-PlayerBackup", "Write-Utf8NoBomFile",
                           "New-Item", "Remove-Item", "SetValue", "CreateSubKey", "DeleteValue",
                           "DeleteSubKey", "WriteAllText", "WriteAllBytes", "CreateDirectory",
                           "Set-RegistryTargetValue", "Restore-RegistryBackupEntry",
                           "Remove-RegistryValueIfPresent", "Remove-CreatedEmptyRegistryKeys",
                           "Merge-RegistryBackupEntries"]
    present_forbidden = [t for t in forbidden_checkonly if t in m_b]
    chk.check(not present_forbidden, "4k60: Invoke-CheckOnly performs zero writes", ", ".join(present_forbidden))
    chk.check("[MPV]" in raw_b and "[PROTECTED]" in raw_b and "[SUMMARY]" in raw_b
              and "return 0" in m_b and "return 1" in m_b,
              "4k60: Invoke-CheckOnly reports mpv/protection/summary and returns 0/1")
    chk.check("DisplayEnhancementService" in raw_b and "EnableRuntimeIfpc" in raw_b,
              "4k60: Invoke-CheckOnly prints protection note for DisplayEnhancementService and EnableRuntimeIfpc")
    chk.check("mpv_issues=" in raw_b and "mf_preferred_issues=" in raw_b and "mft_issues=" in raw_b
              and "potplayer_issues=" in raw_b and "audit_warnings=" in raw_b,
              "4k60: Invoke-CheckOnly summary reports per-audit issue counters")
    chk.check("--ignore-gpu-blocklist" in raw_b and "MediaFoundationVideoCapture" in raw_b,
              "4k60: Invoke-CheckOnly prints Edge optional GPU flags as guidance only")

    raw_b, m_b = body("Invoke-Restore")
    miss = missing_tokens(m_b, ["Assert-ProtectedInvariants", "Test-Path", "Read-PlayerBackupFile",
                                "Restore-MpvConfigFromBackup", "Restore-RegistryBackupEntry",
                                "Remove-CreatedEmptyRegistryKeys", "Test-AccessDeniedException"])
    miss += missing_tokens(raw_b, ["[DENIED]"])
    chk.check(not miss, "4k60: Invoke-Restore restores mpv.conf and registry backup entries with cleanup", ", ".join(miss))
    chk.check("Backup file not found" in raw_b, "4k60: Invoke-Restore fails clearly when backup is missing")
    chk.check("[RESTORED]" in raw_b and "[SUMMARY]" in raw_b and "[RESULT]" in raw_b,
              "4k60: Invoke-Restore reports restore, summary and result lines")

    raw_b, m_b = body("Get-MpvFileStatus")
    miss = missing_tokens(m_b, ["Get-MpvRequiredDirectives", "Get-MpvGeneratedContent", "Get-Utf8TextFile",
                                "MissingDirectives", "ConflictingDirectives", "DuplicateKeys",
                                "MalformedLines", "Optimal"])
    chk.check(not miss, "4k60: Get-MpvFileStatus reports optimal/drift, missing, conflicting, duplicate and malformed lines", ", ".join(miss))

    raw_b, m_b = body("Get-MpvRequiredDirectives")
    miss = missing_tokens(m_b, ["MpvConfigLines", "StartsWith", "IndexOf", "ToLowerInvariant", "Contains"])
    chk.check(not miss, "4k60: Get-MpvRequiredDirectives derives required map from MpvConfigLines", ", ".join(miss))

    raw_b, m_b = body("Get-MpvGeneratedContent")
    chk.check("MpvConfigLines" in m_b and "-join" in m_b, "4k60: Get-MpvGeneratedContent builds CRLF text from MpvConfigLines")


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main() -> int:
    chk = Checker()
    print("=== Caihong DailyPolish: Tablet Debloat + 4K60 Player Configurator Verification ===")
    print("")
    verify_debloat(chk)
    print("")
    verify_players(chk)
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())
