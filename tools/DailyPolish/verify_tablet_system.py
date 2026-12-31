#!/usr/bin/env python3
"""
verify_tablet_system.py
Static verification suite for OnePlus Pad Pro (OPD2404 / SM8650 / caihong)
Windows 11 ARM64 tablet system polish deliverables:
  1. tools/DailyPolish/OptimizeTabletSystem.ps1
     - UTF-8 BOM + pure ASCII body (PowerShell 5.1 codepage-safe)
     - Windows PowerShell 5.1 syntax (no PS6/PS7-only operators or cmdlets)
     - Lexer-aware balanced braces / parens / brackets, no unterminated literals
     - Idempotent, full -WhatIf / -AuditOnly / -Apply / -Revert support
     - 1) Balanced PCIe ASPM & Wi-Fi 7 (WCN7850) power hygiene + per-device guard
     - 2) UFS 4.0 & 16 GB RAM storage/memory hygiene (TRIM, last-access, 8dot3, audit)
     - 3) Windows 11 touch keyboard & tablet ergonomics (+ optional -SetDpi 175/200/225)
     - 4) S0ix / Standby wake-timer cleanup (RTCWAKE AC=0 DC=0)
     - Backup JSON at C:\\WinCaihong\\tablet_polish_backup.json + clean -Revert coverage
     - BEFORE -> AFTER summary table
     - Safety: never disables global ASPM, never weakens WCN7850 guard keys, no remote ops

Exit code 0 only when all checks pass; prints 100% PASS summary.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import Dict, List, Tuple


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


def read_ps1_with_bom_check(path: Path) -> Tuple[bool, str]:
    """Return (has_utf8_bom, normalized_text_without_bom)."""
    raw = path.read_bytes()
    has_bom = raw.startswith(b"\xef\xbb\xbf")
    body = raw[3:] if has_bom else raw
    text = body.decode("utf-8", errors="replace")
    # Normalize CRLF/CR to LF for stable lexing/line accounting
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    return has_bom, text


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
            chunk = src[i : end + 2]
            append_literal(chunk)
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
            chunk = src[i:end]
            append_literal(chunk)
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
                errors.append(f"unterminated single-quoted string starting at line {start_line}")
                break
            append_literal(src[start:i])
            continue

        # Double-quoted string (backtick escape and doubled quote)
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
                errors.append(f"unterminated double-quoted string starting at line {start_line}")
                break
            append_literal(src[start:i])
            continue

        out.append(c)
        if c in "{([":
            brackets.append((c, line))
        elif c in "})]":
            brackets.append((c, line))
        if c == "\n":
            line += 1
        i += 1

    return "".join(out), brackets, errors


def check_bracket_balance(brackets: List[Tuple[str, int]], pairs: Dict[str, str]) -> Tuple[bool, str]:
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


def verify_ps1(chk: Checker, path: Path) -> None:
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return

    has_bom, src = read_ps1_with_bom_check(path)
    code_only, brackets, lex_errors = lex_powershell(src, keep_strings=False)
    no_comments, _, _ = lex_powershell(src, keep_strings=True)

    # --- 1. Encoding and syntax hygiene ---
    chk.check(has_bom, f"{path.name}: UTF-8 BOM present (required for PS 5.1)")
    non_ascii = [(idx + 1, ch) for idx, ch in enumerate(src) if ord(ch) > 127]
    chk.check(len(non_ascii) == 0, f"{path.name}: pure ASCII body (locale/codepage-safe)", f"{len(non_ascii)} non-ASCII chars")
    chk.check(len(lex_errors) == 0, f"{path.name}: no unterminated strings/comments/here-strings", "; ".join(lex_errors))

    ok, err = check_bracket_balance(brackets, {"{": "}", "(": ")", "[": "]"})
    chk.check(ok, f"{path.name}: balanced braces/parens/brackets (lexer-aware)", err)

    # --- 2. PowerShell 5.1 compatibility (zero PS6/PS7 constructs) ---
    for pat, label in [
        (r"\?\?", "null-coalescing (??)"),
        (r"\?\.", "null-conditional (?.)"),
        (r"&&", "pipeline chain (&&)"),
        (r"\|\|", "pipeline chain (||)"),
    ]:
        chk.check(re.search(pat, code_only) is None, f"{path.name}: no PS7 {label}")

    # No '?' token at all in executable code (rules out PS7 ternary operator and conditional helpers)
    q_count = code_only.count("?")
    chk.check(q_count == 0, f"{path.name}: no '?' operator in code (no PS7 ternary/null operators)", f"{q_count} found")

    for pat, label in [
        (r"-AsHashtable", "ConvertFrom-Json -AsHashtable (PS6+)"),
        (r"\bForEach(?:-Object)?\b[^\n]*-Parallel\b", "ForEach-Object -Parallel (PS7+)"),
        (r"-AdditionalChildPath", "Join-Path -AdditionalChildPath (PS6+)"),
        (r"\$IsWindows\b|\$IsLinux\b|\$IsMacOS\b", "PS6 automatic OS variables"),
    ]:
        chk.check(re.search(pat, code_only, re.IGNORECASE) is None, f"{path.name}: no {label}")

    # --- 3. CmdletBinding / parameters / modes / -WhatIf ---
    chk.check(
        re.search(r"\[CmdletBinding\(\s*SupportsShouldProcess\s*=\s*\$true", src, re.IGNORECASE) is not None,
        f"{path.name}: CmdletBinding SupportsShouldProcess=$true",
    )
    required_params = {
        "AuditOnly switch": r"\[switch\]\$AuditOnly\b",
        "Apply switch": r"\[switch\]\$Apply\b",
        "Revert switch": r"\[switch\]\$Revert\b",
        "SetDpi int param default 0": r"\[int\]\$SetDpi\s*=\s*0\b",
        "SetDpi safe preset validation": r"\[ValidateSet\(\s*'0'\s*,\s*'175'\s*,\s*'200'\s*,\s*'225'\s*\)\]",
        "BackupPath default C:\\WinCaihong\\tablet_polish_backup.json": r"\[string\]\$BackupPath\s*=\s*'C:\\WinCaihong\\tablet_polish_backup\.json'",
        "LogPath default C:\\WinCaihong\\tablet_polish.log": r"\[string\]\$LogPath\s*=\s*'C:\\WinCaihong\\tablet_polish\.log'",
    }
    for label, pat in required_params.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: param {label}")

    chk.check("$script:MainCmdlet = $PSCmdlet" in code_only, f"{path.name}: captures $PSCmdlet for nested ShouldProcess")
    chk.check("$WhatIfPreference" in code_only, f"{path.name}: honors $WhatIfPreference for WhatIf dry-run")
    chk.check(
        re.search(r"function\s+Write-PolishLog[\s\S]{0,600}?Write-Host\s+\$line", code_only) is not None
        and re.search(r"function\s+Write-PolishLog[\s\S]{0,600}?Write-Output\s+\$line", code_only) is None,
        f"{path.name}: logging uses Write-Host to keep helper return pipelines clean",
    )
    should_count = len(re.findall(r"\.ShouldProcess\s*\(", code_only))
    chk.check(should_count >= 4, f"{path.name}: ShouldProcess guards across apply/guard/revert/powercfg", f"{should_count} calls")

    # Mutually exclusive modes + safe default
    chk.check(
        re.search(r"if\s*\(\$AuditOnly\)\s*\{\s*\$modeCount\+\+\s*\}\s*if\s*\(\$Apply\)\s*\{\s*\$modeCount\+\+\s*\}\s*if\s*\(\$Revert\)\s*\{\s*\$modeCount\+\+\s*\}", code_only) is not None,
        f"{path.name}: mode exclusivity check (AuditOnly/Apply/Revert)",
    )
    chk.check("if ($modeCount -gt 1)" in src and "exit 2" in code_only, f"{path.name}: rejects conflicting modes with non-zero exit")
    chk.check(
        re.search(r"if\s*\(\$modeCount\s*-eq\s*0\)[\s\S]{0,220}?\$AuditOnly\s*=\s*\$true", code_only) is not None,
        f"{path.name}: safe default to AuditOnly when no mode given",
    )
    chk.check(
        re.search(r"if\s*\(\$AuditOnly\)\s*\{[\s\S]{0,160}?\$modeName\s*=\s*'AuditOnly'", no_comments) is not None
        and re.search(r"\$modeName\s*=\s*'Apply'", no_comments) is not None
        and re.search(r"\$modeName\s*=\s*'Revert'", no_comments) is not None,
        f"{path.name}: mode names AuditOnly/Apply/Revert",
    )
    chk.check("Invoke-AuditMode" in code_only and "Invoke-ApplyMode" in code_only and "Invoke-RevertMode" in code_only,
              f"{path.name}: audit / apply / revert entry functions present")

    audit_fn = re.search(r"function\s+Invoke-AuditMode\s*\{([\s\S]*?)\n\}", code_only)
    audit_body = audit_fn.group(1) if audit_fn else ""
    chk.check(
        audit_fn is not None
        and re.search(
            r"\b(Set-SettingValue|Set-PowerCfgValue|Set-RegistryDword|Set-FsUtilLogicalValue|Set-ServiceStartupMode|Sync-ActivePowerScheme)\b",
            audit_body,
        )
        is None,
        f"{path.name}: AuditOnly mode is strictly read-only (no setter calls)",
    )
    chk.check(
        re.search(
            r"if\s*\(\(-not\s+\$AuditOnly\)\s*-and\s*\(-not\s+\$script:WhatIfActive\)\)[\s\S]{0,420}?Test-IsAdministrator",
            code_only,
        )
        is not None,
        f"{path.name}: AuditOnly and WhatIf skip admin check and log file creation",
    )

    # --- 4. Area 1: Balanced PCIe ASPM & Wi-Fi 7 (WCN7850) Power Hygiene ---
    area1_tokens = {
        "SUB_PCIEXPRESS GUID": r"'SUB_PCIEXPRESS'",
        "PCIe ASPM setting GUID EE12F906-...": r"'EE12F906-D277-404B-B6DA-E5FA1A576DF5'",
        "Wireless subgroup GUID 19cbb8fa-...": r"'19cbb8fa-5279-450e-9fac-8a3d5fedd0c1'",
        "Wireless power saving setting GUID 12bbebe6-...": r"'12bbebe6-58d6-4636-95bb-3217ef867c1a'",
        "powercfg /setacvalueindex SCHEME_CURRENT": r"/setacvalueindex\s+SCHEME_CURRENT\s+\$SubGroupGuid\s+\$SettingGuid\s+\$Value",
        "powercfg /setdcvalueindex SCHEME_CURRENT": r"/setdcvalueindex\s+SCHEME_CURRENT\s+\$SubGroupGuid\s+\$SettingGuid\s+\$Value",
        "powercfg /setactive SCHEME_CURRENT": r"/setactive\s+SCHEME_CURRENT",
    }
    for label, pat in area1_tokens.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: Area 1 {label}")

    area1_specs = [
        ("Global PCIe ASPM AC = Moderate (1)", r"Id\s*=\s*'PcieAspmAc'[\s\S]{0,650}?SubGroup\s*=\s*\$script:SubPcieExpress[\s\S]{0,220}?PowerSource\s*=\s*'AC'[\s\S]{0,120}?TargetValue\s*=\s*1\b"),
        ("Global PCIe ASPM DC = Moderate (1)", r"Id\s*=\s*'PcieAspmDc'[\s\S]{0,650}?SubGroup\s*=\s*\$script:SubPcieExpress[\s\S]{0,220}?PowerSource\s*=\s*'DC'[\s\S]{0,120}?TargetValue\s*=\s*1\b"),
        ("Wireless power saving AC = Max Performance (0)", r"Id\s*=\s*'WifiPowerAc'[\s\S]{0,650}?SubGroup\s*=\s*\$script:SubWireless[\s\S]{0,220}?PowerSource\s*=\s*'AC'[\s\S]{0,120}?TargetValue\s*=\s*0\b"),
        ("Wireless power saving DC = Medium (1)", r"Id\s*=\s*'WifiPowerDc'[\s\S]{0,650}?SubGroup\s*=\s*\$script:SubWireless[\s\S]{0,220}?PowerSource\s*=\s*'DC'[\s\S]{0,120}?TargetValue\s*=\s*1\b"),
    ]
    for label, pat in area1_specs:
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: Area 1 {label}")

    # Ensure global ASPM is never disabled to 0 in literal powercfg calls
    chk.check(
        re.search(r"SUB_PCIEXPRESS[\s\S]{0,80}?\s+0\b", no_comments) is None,
        f"{path.name}: Area 1 never forces global SUB_PCIEXPRESS ASPM to 0 (Off)",
    )

    # --- WCN7850 safety guard ---
    wcn_tokens = {
        "PCI VEN_17CB&DEV_1107 discovery": r"VEN_17CB&DEV_1107",
        "PCI device parameters GUID subkey": r"\$script:WcnPciGuid\s*=\s*'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'",
        "Device Parameters path": r"'Device Parameters'",
        "Legacy PCI fallback key path": r"Join-Path\s+\$dp\s+'PCI'",
        "WDF key path": r"Join-Path\s+\$dp\s+'WDF'",
        "ASPMOptIn key": r"Name\s*=\s*'ASPMOptIn'\s*;\s*Value\s*=\s*0",
        "ASPMOptOut key": r"Name\s*=\s*'ASPMOptOut'\s*;\s*Value\s*=\s*1",
        "D3ColdSupported key": r"Name\s*=\s*'D3ColdSupported'\s*;\s*Value\s*=\s*0",
        "RecoveryDisabled key": r"Name\s*=\s*'RecoveryDisabled'\s*;\s*Value\s*=\s*1",
        "WdfDirectedPowerTransitionEnable key": r"Name\s*=\s*'WdfDirectedPowerTransitionEnable'\s*;\s*Value\s*=\s*0",
        "NIC class GUID {4d36e972-...}": r"\{4d36e972-e325-11ce-bfc1-08002be10318\}",
        "qcwlan Ndi Service match": r"PSObject\.Properties\['Service'\][^\n]*-eq\s+'qcwlan'",
    }
    for label, pat in wcn_tokens.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: WCN7850 guard {label}")

    wcn_dwords = {
        "TxRxDpcEnable = 0": r"TxRxDpcEnable\s*=\s*0\b",
        "RecoveryPolicy = 3": r"RecoveryPolicy\s*=\s*3\b",
        "EnableSecondaryStation = 0": r"EnableSecondaryStation\s*=\s*0\b",
        "DmaAddressWidth = 35": r"DmaAddressWidth\s*=\s*35\b",
        "PCIEPolicy = 1": r"PCIEPolicy\s*=\s*1\b",
        "ASPMValue = 0": r"ASPMValue\s*=\s*0\b",
        "S0D3ColdEnable = 0": r"S0D3ColdEnable\s*=\s*0\b",
        "S0IdleEnable = 0": r"S0IdleEnable\s*=\s*0\b",
        "psQpower = 0": r"psQpower\s*=\s*0\b",
        "LowPowerListenEnable = 0": r"LowPowerListenEnable\s*=\s*0\b",
        "SlpmEventEnable = 0": r"SlpmEventEnable\s*=\s*0\b",
        "IdlePowerSave = 0": r"IdlePowerSave\s*=\s*0\b",
        "D3TimingOpEnable = 0": r"D3TimingOpEnable\s*=\s*0\b",
        "ftEnable = 0": r"ftEnable\s*=\s*0\b",
    }
    for label, pat in wcn_dwords.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: WCN7850 stability {label}")

    # Guard must not weaken WCN7850 keys
    chk.check(
        re.search(r"ASPMOptOut\s*=\s*0\b|S0IdleEnable\s*=\s*1\b|psQpower\s*=\s*1\b|LowPowerListenEnable\s*=\s*1\b|SlpmEventEnable\s*=\s*1\b", no_comments) is None,
        f"{path.name}: WCN7850 guard never weakens ASPM/S0Idle/psQpower/SLPM safety values",
    )

    # --- 5. Area 2: UFS 4.0 & 16 GB RAM Storage/Memory Hygiene ---
    area2_tokens = {
        "FileSystem registry path": r"HKLM:\\SYSTEM\\CurrentControlSet\\Control\\FileSystem",
        "fsutil behavior query": r"& fsutil behavior query \$FsName",
        "fsutil behavior set": r"& fsutil behavior set \$FsName \$Value",
        "DisableDeleteNotify = 0 (TRIM)": r"Id\s*=\s*'NtfsTrim'[\s\S]{0,520}?FsName\s*=\s*'DisableDeleteNotify'[\s\S]{0,200}?TargetValue\s*=\s*0\b",
        "DisableLastAccess = 1 / NtfsDisableLastAccessUpdate": r"Id\s*=\s*'NtfsLastAccess'[\s\S]{0,520}?FsName\s*=\s*'DisableLastAccess'[\s\S]{0,120}?RegFallbackName\s*=\s*'NtfsDisableLastAccessUpdate'[\s\S]{0,160}?TargetValue\s*=\s*1\b",
        "Disable8dot3 = 1 / NtfsDisable8dot3NameCreation": r"Id\s*=\s*'Ntfs8dot3'[\s\S]{0,520}?FsName\s*=\s*'Disable8dot3'[\s\S]{0,120}?RegFallbackName\s*=\s*'NtfsDisable8dot3NameCreation'[\s\S]{0,160}?TargetValue\s*=\s*1\b",
        "NtfsDisableLastAccessUpdate 0x80000001 mapping": r"\[uint64\]2147483648\s*\+\s*\[uint64\]\(\$Value\s*-band\s*3\)",
        "NtfsDisableLastAccessUpdate 2147483649 / 0x80000001 constant": r"2147483649|0x80000001",
        "16 GB RAM DriveInfo C free space audit": r"System\.IO\.DriveInfo[\s\S]{0,260}?AvailableFreeSpace",
        "Pagefile policy read-only audit": r"Win32_ComputerSystem[\s\S]{0,300}?AutomaticManagedPagefile",
        "Memory compression read-only audit": r"Get-MMAgent[\s\S]{0,200}?MemoryCompression",
    }
    for label, pat in area2_tokens.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: Area 2 {label}")

    # Ensure memory/pagefile are not disabled
    chk.check(
        re.search(r"Set-MMAgent|Disable-MMAgent|Set-WmiInstance|Remove-WmiObject|New-SmmAgent|pagefile.*\b0\b", no_comments, re.IGNORECASE) is None,
        f"{path.name}: Area 2 keeps pagefile/memory compression audit-only (never disables)",
    )

    # --- 6. Area 3: Windows 11 Touch Keyboard & Tablet Ergonomics ---
    area3_tokens = {
        "TabletTip 1.7 registry path": r"HKCU:\\Software\\Microsoft\\TabletTip\\1\.7",
        "EnableDesktopModeAutoInvoke = 1": r"ValueName\s*=\s*'EnableDesktopModeAutoInvoke'[\s\S]{0,140}?TargetValue\s*=\s*1\b",
        "TipbandDesiredVisibility = 1": r"ValueName\s*=\s*'TipbandDesiredVisibility'[\s\S]{0,140}?TargetValue\s*=\s*1\b",
        "TabletInputService Automatic": r"ServiceName\s*=\s*'TabletInputService'[\s\S]{0,120}?TargetValue\s*=\s*'Automatic'",
        "Set-Service StartupType": r"Set-Service\s+-Name\s+\$ServiceName\s+-StartupType\s+\$normalized",
        "Optional DPI guarded by DpiPercent > 0": r"if\s*\(\$DpiPercent\s*-gt\s*0\)",
        "DPI preset computation 96 * DpiPercent/100": r"96\.0\s*\*\s*\(\$DpiPercent\s*/\s*100\.0\)",
        "Desktop registry path": r"HKCU:\\Control Panel\\Desktop",
        "DPI LogPixels key": r"ValueName\s*=\s*'LogPixels'",
        "DPI Win8DpiScaling key": r"ValueName\s*=\s*'Win8DpiScaling'[\s\S]{0,140}?TargetValue\s*=\s*1\b",
        "DPI DesktopDPIOverride key": r"ValueName\s*=\s*'DesktopDPIOverride'[\s\S]{0,140}?TargetValue\s*=\s*0\b",
    }
    for label, pat in area3_tokens.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: Area 3 {label}")

    # --- 7. Area 4: S0ix / Standby Wake-Timer Cleanup ---
    area4_tokens = {
        "SUB_SLEEP GUID": r"'SUB_SLEEP'",
        "RTCWAKE GUID BD3B718A-...": r"'BD3B718A-0680-4D9D-8AB2-E1D2B4AC806D'",
        "WakeTimersAc = 0": r"Id\s*=\s*'WakeTimersAc'[\s\S]{0,600}?SubGroup\s*=\s*\$script:SubSleep[\s\S]{0,220}?PowerSource\s*=\s*'AC'[\s\S]{0,120}?TargetValue\s*=\s*0\b",
        "WakeTimersDc = 0": r"Id\s*=\s*'WakeTimersDc'[\s\S]{0,600}?SubGroup\s*=\s*\$script:SubSleep[\s\S]{0,220}?PowerSource\s*=\s*'DC'[\s\S]{0,120}?TargetValue\s*=\s*0\b",
        "S0ix powercfg /a audit": r"powercfg\s+/a[\s\S]{0,300}?S0\s+Low\s+Power\s+Idle",
        "sleepstudy guidance note": r"powercfg\s+/sleepstudy",
    }
    for label, pat in area4_tokens.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: Area 4 {label}")

    # --- 8. Backup JSON + Idempotency + Revert coverage ---
    backup_tokens = {
        "Backup schema fields": r"SchemaVersion\s*=\s*1[\s\S]{0,260}?CreatedUtc[\s\S]{0,160}?LastAppliedUtc[\s\S]{0,200}?Settings\s*=",
        "Backup entry fields BeforeExists/BeforeValue/AppliedValue": r"BeforeValue[\s\S]{0,140}?BeforeExists[\s\S]{0,160}?AppliedValue",
        "ConvertTo-Json -Depth 6": r"ConvertTo-Json\s+-Depth\s+6\b",
        "ConvertFrom-Json load": r"ConvertFrom-Json\b",
        "JSON written UTF-8 with BOM": r"System\.Text\.UTF8Encoding\(\$true\)[\s\S]{0,120}?WriteAllText",
        "Backup save helper call": r"Save-BackupFile\s+-Path\s+\$BackupPath",
        "Backup load helper call": r"Load-BackupFile\s+-Path\s+\$BackupPath",
        "Preserve original backup snapshot on re-apply": r"Merge-BackupEntry\s+-BackupMap\s+\$existingMap",
        "Preserve prior unmatched backup entries": r"foreach\s*\(\$k\s+in\s+\$existingMap\.Keys\)",
        "No-change skip when already at target": r"\$action\s*=\s*'NO-CHANGE'[\s\S]{0,260}?if\s*\(\$matched\)",
        "Backup save suppressed under WhatIf": r"if\s*\(-not\s+\$script:WhatIfActive\)\s*\{\s*\$backupObj\s*=",
    }
    for label, pat in backup_tokens.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: Backup/Idempotency {label}")

    revert_tokens = {
        "Revert PowerCfg restore": r"\$kind -eq\s*'PowerCfg'[\s\S]{0,1600}?Set-PowerCfgValue",
        "Revert RegDword restore": r"\$kind -eq\s*'RegDword'[\s\S]{0,1600}?Set-RegistryDword",
        "Revert RegDword remove when absent before": r"Remove-RegistryPropertyIfExists\s+-Path\s+\$regPath\s+-Name\s+\$valueName",
        "Revert FsUtil restore": r"\$kind -eq\s*'FsUtil'[\s\S]{0,1600}?Set-FsUtilLogicalValue",
        "Revert FsUtil companion registry raw restore": r"BeforeRegExists[\s\S]{0,500}?BeforeRegRaw",
        "Revert ServiceStartup restore": r"\$kind -eq\s*'ServiceStartup'[\s\S]{0,900}?Set-ServiceStartupMode",
        "Revert missing backup returns false": r"Backup file not found or unreadable[\s\S]{0,160}?return\s+\$false",
        "Revert failure sets non-zero exit": r"if\s*\(\s*-not\s+\$revertOk\s*\)\s*\{\s*\$exitCode\s*=\s*1\s*\}",
        "Revert syncs active power scheme": r"if\s*\(\$anyPowerCfgRestored[\s\S]{0,220}?Sync-ActivePowerScheme",
    }
    for label, pat in revert_tokens.items():
        chk.check(re.search(pat, no_comments) is not None, f"{path.name}: Revert {label}")

    # --- 9. Summary table BEFORE -> AFTER ---
    chk.check(
        re.search(r"Format-Table\s+-Property\s+Category,\s*Setting,\s*Before,\s*After,\s*Action", no_comments) is not None,
        f"{path.name}: summary table columns Category/Setting/Before/After/Action",
    )
    chk.check("BEFORE -> AFTER" in src, f"{path.name}: summary header states BEFORE -> AFTER")
    chk.check("Backup JSON:" in src, f"{path.name}: prints backup JSON path after Apply")
    chk.check(re.search(r"exit\s+\$exitCode\b", code_only) is not None, f"{path.name}: ends with explicit exit code")

    # --- 10. Guarded function coverage (all custom functions defined & called) ---
    custom_functions = [
        "Write-PolishLog", "Add-SummaryRow", "Test-IsAdministrator", "Ensure-ParentDirectory",
        "Get-ObjectPropertyValue", "Get-RegistryDword", "Set-RegistryDword", "Remove-RegistryPropertyIfExists",
        "Get-PowerCfgValue", "Set-PowerCfgValue", "Sync-ActivePowerScheme",
        "Invoke-FsUtilQuery", "ConvertFrom-NtfsDisableLastAccessRaw", "Get-FsUtilLogicalValue", "Set-FsUtilLogicalValue",
        "Get-ServiceStartupMode", "Set-ServiceStartupMode", "Get-ManagedSettingsSpecs",
        "Format-PowerCfgLabel", "Format-SettingValue", "Test-ValueMatchesTarget",
        "Get-SettingCurrent", "Set-SettingValue", "New-SettingBackupEntry",
        "Get-Wcn7850PciInstances", "Get-Wcn7850NicClassKeys", "Merge-BackupEntry",
        "Process-WcnGuardGroup", "Invoke-Wcn7850Guard", "Load-BackupFile", "Save-BackupFile",
        "Invoke-AuditMode", "Invoke-ApplyMode", "Invoke-RevertMode", "Add-InformationalAuditRows",
    ]
    missing_defs = [fn for fn in custom_functions if re.search(r"function\s+" + re.escape(fn) + r"\b", src) is None]
    chk.check(len(missing_defs) == 0, f"{path.name}: all {len(custom_functions)} helper functions defined", f"missing {missing_defs}")
    unused_fns = []
    for fn in custom_functions:
        call_pat = r"\b" + re.escape(fn) + r"\b"
        occ = len(re.findall(call_pat, code_only))
        # Definition line contains name too; need at least 2 occurrences (def + call) except main hooks
        if occ < 2:
            unused_fns.append(fn)
    chk.check(len(unused_fns) == 0, f"{path.name}: all helper functions invoked", f"not called {unused_fns}")

    # --- 11. Spec coverage count sanity ---
    spec_ids = re.findall(r"Id\s*=\s*'([A-Za-z0-9]+)'", no_comments)
    expected_ids = [
        "PcieAspmAc", "PcieAspmDc", "WifiPowerAc", "WifiPowerDc",
        "NtfsTrim", "NtfsLastAccess", "Ntfs8dot3",
        "TabletTipAutoInvoke", "TabletTipBandVisibility", "TabletInputServiceStart",
        "DpiLogPixels", "DpiWin8Scaling", "DpiDesktopOverride",
        "WakeTimersAc", "WakeTimersDc",
    ]
    missing_ids = [sid for sid in expected_ids if sid not in spec_ids]
    chk.check(len(missing_ids) == 0, f"{path.name}: all {len(expected_ids)} managed setting specs present", f"missing {missing_ids}")

    # --- 12. Safety: no remote/tablet access, no destructive system actions ---
    risky_full = [
        (r"\badb\b", "adb"),
        (r"\bssh\b", "ssh"),
        (r"\bscp\b", "scp"),
        (r"Invoke-WebRequest", "Invoke-WebRequest"),
        (r"Invoke-RestMethod", "Invoke-RestMethod"),
        (r"Test-Connection", "Test-Connection"),
        (r"\b(?:shutdown|Restart-Computer|Stop-Computer)\b", "shutdown/reboot command"),
        (r"\b(?:Clear-Disk|Format-Volume|Initialize-Disk)\b", "disk wipe/format command"),
        (r"Remove-Item\s+[^\n]*-Recurse", "recursive Remove-Item"),
        (r"powercfg\s+/h\s+off", "powercfg /h off"),
    ]
    for pat, label in risky_full:
        chk.check(re.search(pat, no_comments, re.IGNORECASE) is None, f"{path.name}: safety no {label}")

    # Remove-ItemProperty must only exist inside Remove-RegistryPropertyIfExists helper
    remove_prop_calls = re.findall(r"Remove-ItemProperty", code_only)
    chk.check(len(remove_prop_calls) == 1, f"{path.name}: Remove-ItemProperty only in Revert helper", f"{len(remove_prop_calls)} occurrences")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify OptimizeTabletSystem.ps1 static correctness")
    default_root = Path(__file__).resolve().parents[2]
    parser.add_argument("--root", default=str(default_root), help="Repository root (SharkyWoA-caihong)")
    args = parser.parse_args()

    root = Path(args.root)
    ps1_path = root / "tools" / "DailyPolish" / "OptimizeTabletSystem.ps1"

    chk = Checker()
    verify_ps1(chk, ps1_path)
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())