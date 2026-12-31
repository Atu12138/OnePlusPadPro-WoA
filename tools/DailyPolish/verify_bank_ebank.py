#!/usr/bin/env python3
"""
verify_bank_ebank.py
Static verification suite for tools/DailyPolish/OptimizeBankEBank.ps1

Target design: Chinese enterprise e-banking (ABC / ICBC / PSBC) + USB U-Key
(Tendyron / FeiTian / HDZB / CIDCPSBC) readiness optimizer for OnePlus Pad Pro
Windows 11 ARM64 (3000x2120, 200% DPI), PowerShell 5.1 compatible.

Checks:
  1. File hygiene / encoding: exists, non-empty, pure ASCII, no BOM,
     #requires -Version 5.1, comment-based help, schema/tool constants.
  2. PowerShell 5.1 syntax hygiene (lexer-aware, comments/strings aware):
     unterminated strings/comments, balanced braces/parens/brackets,
     no PS7-only operators (??, ?., &&, ||, ?), no -Parallel/-AsHashtable.
  3. CLI surface: -CheckOnly / -Apply / -Restore / -BankingServicesOnly /
     -StopBankingServices, default CheckOnly when no switch given, exit 2 on
     conflicting modes, exact backup path default, dispatch wiring.
  4. Safety guards: DisplayEnhancementService / EnableRuntimeIfpc / Adreno750 /
     QcomPower never targeted, Assert-SafetyInvariants defined and called by
     every mode.
  5. Backup-before-write: full JSON backup saved before ANY write in
     Invoke-Apply, first snapshot preserved across repeated -Apply calls,
     merge-safe sections, refuse-to-overwrite corrupt backup.
  6. USB U-Key anti-disconnect: USB selective suspend GUIDs + AC/DC 0 via
     powercfg + setactive, MSPower_DeviceEnable root/generic hubs, AutoPlay
     NoDriveTypeAutoRun = 0xB5 DWORD.
  7. SmartCard & Certificate Propagation: SCardSvr / CertPropSvc Automatic +
     Running, snapshot/restore of start mode and state.
  8. Edge SleepingTabsBlockedForUrls: all 6 bank/local patterns, merge-safe
     append (no wiping unrelated entries, no duplicates), restore original.
  9. High-DPI AppCompat Layers (v1.1.0 dual-root depth-3 discovery):
     GDIDPISCALING DPIUNAWARE for PSBC ClientEBank / PowerAssist / Infosec
     PSBCNetSignCNG, ICBC explicit paths, and ABC* dirs under BOTH
     Program Files (x86) and Program Files; abcEBService ImagePath parent
     directory discovery; exclusions (unins*/setup*/uninstall*); idempotent,
     restore-aware.
 10. CheckOnly audit: MSVCP120/MSVCR120 SysWOW64 x86 PE machine 0x014C +
     size > 64KB, USB suspend, services + CSIIPowerService process, Edge
     coverage, read-only Edge Permanent IE Mode audit
     (InternetExplorerIntegrationLevel == 1 + InternetExplorerIntegrationSiteList
     -> existing edge_ie_sitelist.xml; PASS/INFO only, never FAIL), AutoRun,
     Layers, PnP U-Key detection, strict zero-write body.
 11. Banking services convenience switches: start/stop the 5 x86 bank
     services; -Apply never stops them (keeps them running).
 12. Restore completeness across every section.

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


def read_text_bytes(path: Path) -> bytes:
    return path.read_bytes()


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
      - Handles here-strings (@'...'@ / @"..."@), single-quoted and
        double-quoted strings (with PS doubled-quote escapes and backtick).
      - Collects bracket pairs only from executable code outside comments
        and strings.
      - If keep_strings is False, blanks string contents too (newlines kept).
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


def extract_array_assignment(src: str, var_name: str) -> str:
    """Extract the `@( ... )` block assigned to $script:<var_name>."""
    m = re.search(r"\$script:" + re.escape(var_name) + r"\s*=\s*@\(", src)
    if not m:
        return ""
    start = m.start()
    end_m = re.search(r"(?m)^\)\s*$", src[m.end() :])
    if not end_m:
        return ""
    return src[start : m.end() + end_m.end()]


def code_of(src: str) -> str:
    """Strip comments and string literals, keeping executable code only."""
    stripped, _, _ = lex_powershell(src, keep_strings=False)
    return stripped


def verify_ps1(chk: Checker, path: Path) -> None:
    # ------------------------------------------------------------------
    # 1. File hygiene / encoding
    # ------------------------------------------------------------------
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return

    raw = read_text_bytes(path)
    src = read_text(path)
    lines = src.split("\n")

    chk.check(len(raw) > 20000, f"{path.name}: non-trivial file size ({len(raw)} bytes)")
    chk.check(len(lines) > 400, f"{path.name}: substantial script ({len(lines)} lines)")
    chk.check(all(b < 128 for b in raw), f"{path.name}: pure ASCII (PowerShell 5.1 / codepage safe)")
    chk.check(not raw.startswith(b"\xef\xbb\xbf"), f"{path.name}: no UTF-8 BOM")
    chk.check(b"\x00" not in raw, f"{path.name}: no NUL bytes")
    chk.check(lines[0].strip() == "#requires -Version 5.1", f"{path.name}: first line is #requires -Version 5.1")
    chk.check("$ErrorActionPreference = 'Stop'" in src, f"{path.name}: sets $ErrorActionPreference = 'Stop'")
    chk.check("[CmdletBinding()]" in src and re.search(r"(?m)^param\(", src) is not None, f"{path.name}: advanced function param block present")

    for tag in (".SYNOPSIS", ".DESCRIPTION", ".PARAMETER CheckOnly", ".PARAMETER Apply",
                ".PARAMETER Restore", ".PARAMETER BankingServicesOnly",
                ".PARAMETER StopBankingServices", ".EXAMPLE", ".NOTES"):
        chk.check(tag in src, f"{path.name}: comment-based help has {tag}")

    chk.check("$script:ToolName = 'OptimizeBankEBank.ps1'" in src, f"{path.name}: ToolName constant exact")
    chk.check("$script:ToolVersion = '1.1.0'" in src, f"{path.name}: ToolVersion constant set to 1.1.0")
    chk.check("Version 1.1.0" in src, f"{path.name}: header documents version 1.1.0")
    chk.check("$script:SchemaVersion = 1" in src, f"{path.name}: SchemaVersion constant = 1")
    chk.check("Exit codes: 0 = compliant or success, 1 = drift or failure, 2 = usage error." in src, f"{path.name}: exit code contract documented")

    # ------------------------------------------------------------------
    # 2. PowerShell 5.1 syntax hygiene (lexer-aware)
    # ------------------------------------------------------------------
    code_only, brackets, lex_errors = lex_powershell(src, keep_strings=False)
    chk.check(len(lex_errors) == 0, f"{path.name}: lexer found no unterminated strings/comments", "; ".join(lex_errors))
    ok_brace, detail_brace = check_bracket_balance([b for b in brackets if b[0] in "{}"], {"{": "}"})
    chk.check(ok_brace, f"{path.name}: braces balanced", detail_brace)
    ok_paren, detail_paren = check_bracket_balance([b for b in brackets if b[0] in "()"], {"(": ")"})
    chk.check(ok_paren, f"{path.name}: parentheses balanced", detail_paren)
    ok_brack, detail_brack = check_bracket_balance([b for b in brackets if b[0] in "[]"], {"[": "]"})
    chk.check(ok_brack, f"{path.name}: square brackets balanced", detail_brack)

    chk.check("??" not in code_only, f"{path.name}: no PS7 null-coalescing operator (??)")
    chk.check("?." not in code_only, f"{path.name}: no PS7 null-conditional access (?.)")
    chk.check("&&" not in code_only, f"{path.name}: no PS7 pipeline chain operator (&&)")
    chk.check("||" not in code_only, f"{path.name}: no PS7 pipeline chain operator (||)")
    chk.check("?" not in code_only, f"{path.name}: no ternary/null-conditional '?' in executable code")
    chk.check("-Parallel" not in code_only, f"{path.name}: no PS7-only ForEach-Object -Parallel")
    chk.check("-AsHashtable" not in code_only, f"{path.name}: no PS7-only ConvertFrom-Json -AsHashtable")
    chk.check("::new(" not in code_only, f"{path.name}: uses New-Object style (PS 5.1 friendly)")
    chk.check("$PSScriptRoot" not in src, f"{path.name}: path handling is argument/constant based (no CWD-sensitive $PSScriptRoot)")

    # ------------------------------------------------------------------
    # 3. CLI surface & mode dispatch
    # ------------------------------------------------------------------
    chk.check("[switch]$CheckOnly" in src, f"{path.name}: parameter -CheckOnly declared")
    chk.check("[switch]$Apply" in src, f"{path.name}: parameter -Apply declared")
    chk.check("[switch]$Restore" in src, f"{path.name}: parameter -Restore declared")
    chk.check("[switch]$BankingServicesOnly" in src, f"{path.name}: parameter -BankingServicesOnly declared")
    chk.check("[switch]$StopBankingServices" in src, f"{path.name}: parameter -StopBankingServices declared")
    chk.check(
        "[string]$BackupPath = 'C:\\ProgramData\\CaihongDailyPolish\\BankEBank_backup.json'" in src,
        f"{path.name}: default BackupPath exact (C:\\ProgramData\\CaihongDailyPolish\\BankEBank_backup.json)",
    )
    chk.check("$script:BackupPath = $BackupPath" in src, f"{path.name}: BackupPath wired into script scope")
    chk.check("if ($modeCount -eq 0)" in src and "$CheckOnly = $true" in src, f"{path.name}: default mode is -CheckOnly when no switch given")
    chk.check("if ($modeCount -ne 1)" in src and "exit 2" in src, f"{path.name}: conflicting modes print usage and exit 2")
    chk.check(re.search(r"if \(\$CheckOnly\) \{\s*\$exitCode = Invoke-CheckOnly", src) is not None, f"{path.name}: dispatch -CheckOnly -> Invoke-CheckOnly")
    chk.check("elseif ($Apply) {" in src and "$exitCode = Invoke-Apply" in src, f"{path.name}: dispatch -Apply -> Invoke-Apply")
    chk.check("elseif ($Restore) {" in src and "$exitCode = Invoke-Restore" in src, f"{path.name}: dispatch -Restore -> Invoke-Restore")
    chk.check("elseif ($BankingServicesOnly) {" in src and "$exitCode = Invoke-BankingServicesStart" in src, f"{path.name}: dispatch -BankingServicesOnly -> Invoke-BankingServicesStart")
    chk.check("elseif ($StopBankingServices) {" in src and "$exitCode = Invoke-BankingServicesStop" in src, f"{path.name}: dispatch -StopBankingServices -> Invoke-BankingServicesStop")
    chk.check("Show-Usage" in src and "exit $exitCode" in src and "exit 1" in src, f"{path.name}: top-level try/catch with exit codes")
    usage_body = extract_function_body(src, "Show-Usage")
    for sw in ("-CheckOnly", "-Apply", "-Restore", "-BankingServicesOnly", "-StopBankingServices"):
        chk.check(sw in usage_body, f"{path.name}: Show-Usage documents {sw}")

    for fn in ("Invoke-CheckOnly", "Invoke-Apply", "Invoke-Restore",
               "Invoke-BankingServicesStart", "Invoke-BankingServicesStop",
               "Assert-SafetyInvariants", "Get-BankGuiExecutables", "Get-EdgeWhitelistState",
               "Add-EdgeWhitelistPatterns", "Restore-EdgeWhitelistSnapshot", "Get-PeImageInfo",
               "Get-PowerSchemeUsbSuspend", "Set-PowerSchemeUsbSuspend", "Get-UsbHubPowerInstances",
               "Set-HighDpiLayerForExecutable", "Save-BankBackupFile", "Read-BankBackupFile",
               "Merge-SnapshotList", "New-EmptyBankBackup", "Get-ServiceBackupSnapshot",
               "Get-BankExeFilesByDepth", "Get-AbcServiceInstallDirectory",
               "Get-EdgeIeModeState", "Resolve-LocalPolicyFilePath"):
        chk.check(f"function {fn} {{" in src, f"{path.name}: function {fn} defined")

    # ------------------------------------------------------------------
    # 4. Safety guard invariants
    # ------------------------------------------------------------------
    protected_block = extract_array_assignment(src, "ProtectedServices")
    chk.check("'DisplayEnhancementService'" in protected_block, f"{path.name}: ProtectedServices contains DisplayEnhancementService")
    forbidden_block = extract_array_assignment(src, "ForbiddenRegistryTokens")
    for token in ("DisplayEnhancementService", "EnableRuntimeIfpc", "Adreno750", "QcomPower"):
        chk.check(token in forbidden_block, f"{path.name}: ForbiddenRegistryTokens contains {token}")

    guard_body = extract_function_body(src, "Assert-SafetyInvariants")
    chk.check("foreach ($svc in $script:ProtectedServices)" in guard_body, f"{path.name}: Assert-SafetyInvariants checks ProtectedServices")
    chk.check("foreach ($token in $script:ForbiddenRegistryTokens)" in guard_body, f"{path.name}: Assert-SafetyInvariants checks ForbiddenRegistryTokens")
    chk.check("throw (" in guard_body, f"{path.name}: Assert-SafetyInvariants throws on violation")
    chk.check("return $true" in guard_body, f"{path.name}: Assert-SafetyInvariants returns true when intact")

    guard_calls = code_only.count("[void](Assert-SafetyInvariants)")
    chk.check(guard_calls >= 5, f"{path.name}: Assert-SafetyInvariants invoked in every mode ({guard_calls} calls)")
    for fn in ("Invoke-CheckOnly", "Invoke-Apply", "Invoke-Restore",
               "Invoke-BankingServicesStart", "Invoke-BankingServicesStop"):
        body = code_of(extract_function_body(src, fn))
        chk.check("[void](Assert-SafetyInvariants)" in body, f"{path.name}: {fn} runs Assert-SafetyInvariants")

    mutator_tokens = ("Set-Service", "Stop-Service", "Start-Service", "Restart-Service",
                      "sc.exe", "Set-ItemProperty", "New-ItemProperty", "SetValue",
                      "DeleteValue", "CreateSubKey", "Set-CimInstance")
    protected_lines = [ln for ln in src.split("\n") if "DisplayEnhancementService" in ln]
    chk.check(
        all(not any(tok in ln for tok in mutator_tokens) for ln in protected_lines),
        f"{path.name}: no service/registry mutator line references DisplayEnhancementService",
    )

    code_without_guards = code_only.replace(forbidden_block, "").replace(protected_block, "")
    for token in ("EnableRuntimeIfpc", "Adreno750", "Adreno", "QcomPower"):
        chk.check(token not in code_without_guards, f"{path.name}: no executable reference to {token} outside guard lists")
    chk.check("DisplayEnhancementService" not in code_without_guards, f"{path.name}: DisplayEnhancementService only appears in guard lists")

    targets_block = extract_array_assignment(src, "RegistryTargets")
    chk.check(targets_block != "", f"{path.name}: RegistryTargets array defined")
    for token in ("EnableRuntimeIfpc", "Adreno750", "QcomPower", "DisplayEnhancementService", "Adreno"):
        chk.check(token not in targets_block, f"{path.name}: RegistryTargets free of forbidden token {token}")
    chk.check("It NEVER touches EnableRuntimeIfpc" in src, f"{path.name}: header documents EnableRuntimeIfpc is never touched")
    chk.check("DisplayEnhancementService" in src, f"{path.name}: header documents never touching DisplayEnhancementService")

    # ------------------------------------------------------------------
    # 5. Backup-before-write & schema
    # ------------------------------------------------------------------
    chk.check("Save-BankBackupFile" in src and "Write-Utf8NoBomFile -Path $Path -Text $json" in extract_function_body(src, "Save-BankBackupFile"), f"{path.name}: Save-BankBackupFile writes JSON to disk")
    save_body = extract_function_body(src, "Save-BankBackupFile")
    chk.check("ConvertTo-Json -InputObject $Backup -Depth 12" in save_body, f"{path.name}: backup serialized with ConvertTo-Json -Depth 12")
    chk.check("Write-Utf8NoBomFile" in save_body, f"{path.name}: backup written through atomic UTF-8 helper")
    chk.check("UTF8Encoding -ArgumentList $false" in extract_function_body(src, "Write-Utf8NoBomFile"), f"{path.name}: backup is UTF-8 no BOM")

    schema_body = extract_function_body(src, "New-EmptyBankBackup")
    for section in ("SchemaVersion", "CreatedUtc", "Power", "UsbPower", "RegistryValues", "EdgeWhitelist", "Layers", "Services"):
        chk.check(section in schema_body, f"{path.name}: backup schema contains section {section}")

    apply_raw = extract_function_body(src, "Invoke-Apply")
    apply_code = code_of(apply_raw)
    chk.check("Save-BankBackupFile -Path $script:BackupPath -Backup $backup" in apply_code, f"{path.name}: Invoke-Apply calls Save-BankBackupFile")
    write_markers = [
        "Set-PowerSchemeUsbSuspend",
        "Set-CimInstance",
        "Set-RegistryTargetValue",
        "Set-Service",
        "Start-Service",
        "Add-EdgeWhitelistPatterns",
        "Set-HighDpiLayerForExecutable",
    ]
    save_idx = apply_code.find("Save-BankBackupFile")
    chk.check(save_idx >= 0, f"{path.name}: Save-BankBackupFile call located in Invoke-Apply")
    first_write_idx = min((apply_code.find(m) for m in write_markers if apply_code.find(m) >= 0), default=-1)
    chk.check(first_write_idx > 0, f"{path.name}: write phase present in Invoke-Apply")
    chk.check(save_idx < first_write_idx, f"{path.name}: backup saved BEFORE first write in Invoke-Apply", f"save={save_idx} first_write={first_write_idx}")
    for marker in write_markers:
        pos = apply_code.find(marker)
        chk.check(pos > save_idx, f"{path.name}: {marker} only invoked after backup save")

    chk.check("$existingPowerCaptured" in apply_code and "$backup.Power = $existingPower" in apply_code, f"{path.name}: backup preserves first Power snapshot")
    chk.check("$backup.CreatedUtc = $existingCreated" in apply_code, f"{path.name}: backup preserves original CreatedUtc")
    chk.check("$backup.EdgeWhitelist = $existingEdge" in apply_code, f"{path.name}: backup preserves original EdgeWhitelist snapshot")
    chk.check("Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'UsbPower')" in apply_raw, f"{path.name}: UsbPower merged without overwriting first snapshot")
    chk.check("Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'RegistryValues')" in apply_raw, f"{path.name}: RegistryValues merged without overwriting first snapshot")
    chk.check("Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'Layers')" in apply_raw, f"{path.name}: Layers merged without overwriting first snapshot")
    chk.check("Merge-SnapshotList -Existing (Get-ObjectPropertyValue $existingBackup 'Services')" in apply_raw, f"{path.name}: Services merged without overwriting first snapshot")
    merge_body = extract_function_body(src, "Merge-SnapshotList")
    chk.check("$seen -notcontains $keyText" in merge_body, f"{path.name}: Merge-SnapshotList keeps existing entries and only appends unseen ones")
    chk.check("refusing to overwrite it" in apply_raw, f"{path.name}: corrupt existing backup is never overwritten")
    chk.check("Unsupported backup schema version" in apply_raw, f"{path.name}: backup schema version validated")
    chk.check(apply_code.find("Get-PowerSchemeUsbSuspend") < save_idx, f"{path.name}: snapshots collected before backup save")
    chk.check(apply_code.find("Get-EdgeWhitelistState") < save_idx, f"{path.name}: Edge snapshot collected before backup save")
    chk.check(apply_code.find("Get-BankGuiExecutables") < save_idx, f"{path.name}: Layers snapshot collected before backup save")
    chk.check(apply_code.find("Get-ServiceBackupSnapshot") < save_idx, f"{path.name}: Service snapshots collected before backup save")
    chk.check("if (-not (Test-IsAdministrator))" in apply_code, f"{path.name}: Invoke-Apply requires Administrator")

    # ------------------------------------------------------------------
    # 6. USB U-Key anti-disconnect
    # ------------------------------------------------------------------
    chk.check("$script:UsbSubgroupGuid = '2a737441-1930-4402-8d77-b2bebba308a3'" in src, f"{path.name}: USB power subgroup GUID exact")
    chk.check("$script:UsbSuspendSettingGuid = '48e6b7a6-50f5-4782-a5d4-53bb8f07e226'" in src, f"{path.name}: USB selective suspend setting GUID exact")
    set_power_body = extract_function_body(src, "Set-PowerSchemeUsbSuspend")
    chk.check("'/setacvalueindex', 'SCHEME_CURRENT'" in set_power_body, f"{path.name}: powercfg /setacvalueindex SCHEME_CURRENT used")
    chk.check("'/setdcvalueindex', 'SCHEME_CURRENT'" in set_power_body, f"{path.name}: powercfg /setdcvalueindex SCHEME_CURRENT used")
    chk.check("'/setactive', 'SCHEME_CURRENT'" in set_power_body, f"{path.name}: powercfg /setactive SCHEME_CURRENT used")
    chk.check("Set-PowerSchemeUsbSuspend -ACValue 0 -DCValue 0" in apply_code, f"{path.name}: -Apply sets USB selective suspend AC=0 DC=0")
    get_power_body = extract_function_body(src, "Get-PowerSchemeUsbSuspend")
    chk.check("'/query', 'SCHEME_CURRENT'" in get_power_body, f"{path.name}: powercfg /query SCHEME_CURRENT used for audit")
    chk.check("0x([0-9A-Fa-f]{1,8})" in get_power_body, f"{path.name}: powercfg hex AC/DC values parsed")
    chk.check("[int]$powerAfter.AC -eq 0 -and [int]$powerAfter.DC -eq 0" in apply_code, f"{path.name}: -Apply verifies AC=0 and DC=0 after apply")

    hub_body = extract_function_body(src, "Get-UsbHubPowerInstances")
    chk.check("'root/wmi'" in hub_body and "'MSPower_DeviceEnable'" in hub_body, f"{path.name}: MSPower_DeviceEnable queried from root/wmi")
    chk.check("ROOT_HUB|GENERIC_HUB" in hub_body, f"{path.name}: USB Root Hub / Generic Hub instances matched")
    chk.check("$inst.Enable = $false" in apply_code, f"{path.name}: -Apply sets Enable=$false on hub instances")
    chk.check("Set-CimInstance -InputObject $inst -ErrorAction Stop" in apply_code, f"{path.name}: hub power-off disabled via Set-CimInstance")
    chk.check("Could not update" in apply_raw and "WARN" in apply_raw, f"{path.name}: hub WMI errors ignored gracefully as warnings")

    chk.check("$script:ExplorerPolicyKey = 'SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer'" in src, f"{path.name}: AutoPlay policy key path exact")
    chk.check("$script:NoDriveTypeAutoRunValue = 0xB5" in src, f"{path.name}: NoDriveTypeAutoRun target value 0xB5")
    chk.check("Name = 'NoDriveTypeAutoRun'; Kind = 'DWord'; Value = 0xB5" in targets_block, f"{path.name}: RegistryTargets has NoDriveTypeAutoRun DWORD 0xB5")
    chk.check("Disable AutoPlay/AutoRun" in targets_block, f"{path.name}: RegistryTargets purpose documented for U-Key virtual CD-ROM AutoPlay")
    chk.check("$hubIds -contains $id" in hub_body and "Get-PnpDevice -PresentOnly" in hub_body, f"{path.name}: hub instances also matched via PnP USB hub device IDs")
    chk.check("$inst.Enable = $false" in hub_body or "$inst.Enable = $false" in apply_code, f"{path.name}: hub Enable property set to false")

    # ------------------------------------------------------------------
    # 7. SmartCard & Certificate Propagation services
    # ------------------------------------------------------------------
    chk.check("$script:SmartCardServices = @('SCardSvr', 'CertPropSvc')" in src, f"{path.name}: SmartCardServices = SCardSvr + CertPropSvc")
    chk.check("Set-Service -Name $svcName -StartupType Automatic -ErrorAction Stop" in apply_code, f"{path.name}: -Apply sets SCardSvr/CertPropSvc StartupType Automatic")
    chk.check("Start-Service -Name $svcName -ErrorAction Stop" in apply_code, f"{path.name}: -Apply starts SCardSvr/CertPropSvc")
    svc_snap_body = extract_function_body(src, "Get-ServiceBackupSnapshot")
    chk.check("StartMode = [string]$cim.StartMode" in svc_snap_body and "State = [string]$cim.State" in svc_snap_body, f"{path.name}: service snapshot records StartMode + State")
    chk.check("Win32_Service" in svc_snap_body, f"{path.name}: service state read via Win32_Service CIM")
    conv_body = extract_function_body(src, "ConvertTo-ServiceStartupType")
    chk.check("'Auto'        { return 'Automatic' }" in conv_body, f"{path.name}: Auto start mode maps to Automatic for restore")
    chk.check("'Manual'" in conv_body and "'Disabled'" in conv_body, f"{path.name}: Manual/Disabled start modes mapped for restore")
    chk.check("foreach ($svcName in $script:SmartCardServices)" in apply_code, f"{path.name}: -Apply iterates SmartCardServices only")
    chk.check("foreach ($svcName in $script:SmartCardServices)" in extract_function_body(src, "Invoke-CheckOnly"), f"{path.name}: -CheckOnly audits SmartCardServices")

    # ------------------------------------------------------------------
    # 8. Edge SleepingTabsBlockedForUrls whitelist
    # ------------------------------------------------------------------
    chk.check("$script:EdgeWhitelistKey = 'SOFTWARE\\Policies\\Microsoft\\Edge\\SleepingTabsBlockedForUrls'" in src, f"{path.name}: Edge policy key path exact")
    edge_block = extract_array_assignment(src, "EdgeWhitelistPatterns")
    for pattern in ("[*.]abchina.com", "[*.]abchina.com.cn", "[*.]icbc.com.cn", "[*.]psbc.com", "127.0.0.1", "localhost"):
        chk.check(f"'{pattern}'" in edge_block, f"{path.name}: Edge whitelist pattern {pattern} present")

    edge_state_body = extract_function_body(src, "Get-EdgeWhitelistState")
    chk.check("OpenSubKey($script:EdgeWhitelistKey, $false)" in edge_state_body, f"{path.name}: Get-EdgeWhitelistState is read-only OpenSubKey(false)")
    chk.check("Missing = @($missing)" in edge_state_body and "Compliant = ($missing.Count -eq 0)" in edge_state_body, f"{path.name}: Get-EdgeWhitelistState reports Missing + Compliant")
    chk.check("KeyExisted = $keyExisted" in edge_state_body, f"{path.name}: Get-EdgeWhitelistState records KeyExisted")

    add_edge_body = extract_function_body(src, "Add-EdgeWhitelistPatterns")
    add_edge_code = code_of(add_edge_body)
    chk.check("CreateSubKey($script:EdgeWhitelistKey)" in add_edge_body, f"{path.name}: Add-EdgeWhitelistPatterns opens policy key for append")
    chk.check("if ($existing -contains $norm) { continue }" in add_edge_body, f"{path.name}: existing whitelist patterns detected (idempotent, no duplicates)")
    chk.check("$sub.SetValue($valueName, $pattern, [Microsoft.Win32.RegistryValueKind]::String)" in add_edge_body, f"{path.name}: missing patterns appended as REG_SZ values")
    chk.check("DeleteValue" not in add_edge_code and "DeleteSubKey" not in add_edge_code, f"{path.name}: Add-EdgeWhitelistPatterns never deletes existing entries")
    chk.check("Set-ItemProperty" not in add_edge_body, f"{path.name}: Edge key modified via .NET registry API (no whole-key clobber)")
    chk.check("foreach ($valueName in @($sub.GetValueNames()))" in add_edge_body, f"{path.name}: existing unrelated Edge values are enumerated before appending")

    restore_edge_body = extract_function_body(src, "Restore-EdgeWhitelistSnapshot")
    chk.check("$patternSet -contains $norm" in restore_edge_body, f"{path.name}: restore only removes values matching managed whitelist patterns")
    chk.check("$sub.DeleteValue($valueName, $false)" in restore_edge_body, f"{path.name}: restore deletes added whitelist values")
    chk.check("foreach ($oe in $originalEntries)" in restore_edge_body, f"{path.name}: restore re-applies original entries")
    chk.check("-not $keyExisted -and $remainingValues.Count -eq 0" in restore_edge_body, f"{path.name}: restore deletes key only if it did not exist before and is empty")
    chk.check("OriginalEntries" in extract_function_body(src, "Invoke-Apply"), f"{path.name}: -Apply snapshots OriginalEntries before merging")
    chk.check("$edgeAfter.Compliant" in apply_code, f"{path.name}: -Apply verifies whitelist coverage after adding")
    chk.check("Get-EdgeWhitelistState" in extract_function_body(src, "Invoke-CheckOnly"), f"{path.name}: -CheckOnly audits Edge whitelist")

    # ------------------------------------------------------------------
    # 9. High-DPI AppCompat Layers (v1.1.0 dual-root depth-3 discovery)
    # ------------------------------------------------------------------
    chk.check("$script:LayersKey = 'SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers'" in src, f"{path.name}: AppCompatFlags Layers key path exact")
    chk.check("$script:HighDpiLayerFlags = '~ GDIDPISCALING DPIUNAWARE'" in src, f"{path.name}: High-DPI layer command line exact (~ GDIDPISCALING DPIUNAWARE)")
    chk.check("$script:HighDpiLayerToken = 'GDIDPISCALING'" in src, f"{path.name}: GDIDPISCALING token constant present")

    exe_body = extract_function_body(src, "Get-BankGuiExecutables")
    # PSBC ClientEBank / PowerAssist / Infosec PSBCNetSignCNG
    for exe_name in ("ClientEBankPSBC.exe", "EBankTool.exe", "ClientEBankLoading.exe",
                     "PowerAssistPSBC.exe", "PowerAssistLoading.exe",
                     "PSBCNetSignCNG.exe"):
        chk.check(f"'{exe_name}'" in exe_body, f"{path.name}: discovery covers PSBC executable {exe_name}")
    chk.check("'PinInput.exe'" in exe_body and "(?i)\\\\PSBCNetSignCNG\\\\" in exe_body, f"{path.name}: PinInput.exe matched only under PSBCNetSignCNG (x86\\PinInput.exe)")
    # ICBC explicit directories and executables
    for exe_name in ("ICBCEBankAssist.exe", "RunEBank.exe", "D4Tool_ICBC.exe", "icbc_TDR_usbkey_edge.exe"):
        chk.check(f"'{exe_name}'" in exe_body, f"{path.name}: discovery covers ICBC executable {exe_name}")
    for rel in (
        "ICBCEbankTools\\ICBCSetupIntegration\\ICBCEBankAssist.exe",
        "ICBCEbankTools\\ICBCSetupIntegration\\RunEBank.exe",
        "ICBCEbankTools\\Tendyron\\D4Tool_ICBC.exe",
        "ICBCEbankTools\\ICBCEbankPlugin\\icbc_TDR_usbkey_edge.exe",
    ):
        chk.check(rel in exe_body, f"{path.name}: ICBC explicit path probed: {rel}")
    # Both Program Files roots, bounded depth 3, directory exclusions
    chk.check("${env:ProgramFiles(x86)}" in exe_body, f"{path.name}: discovery uses ProgramFiles(x86) environment root")
    chk.check("'C:\\Program Files (x86)'" in exe_body, f"{path.name}: discovery falls back to C:\\Program Files (x86)")
    chk.check("$env:ProgramFiles" in exe_body, f"{path.name}: discovery uses ProgramFiles environment root")
    chk.check("'C:\\Program Files'" in exe_body, f"{path.name}: discovery falls back to C:\\Program Files")
    chk.check("Get-BankExeFilesByDepth -RootDir $root -MaxDepth 3" in exe_body, f"{path.name}: both roots scanned with bounded depth 3")
    chk.check("$excludeDirRegex = '(?i)^(unins|setup|uninstall)'" in exe_body, f"{path.name}: unins*/setup*/uninstall* directories excluded")
    chk.check("unins|uninstall|setup|install|update" in exe_body, f"{path.name}: uninstallers/updaters excluded from Layers discovery")
    chk.check("$abcDirRegex = '(?i)^ABC'" in exe_body and "$topDir -match $abcDirRegex" in exe_body, f"{path.name}: ABC* top-level install dirs scanned under both roots")
    chk.check("return @($found | Sort-Object -Unique)" in exe_body, f"{path.name}: discovered EXE list deduplicated")

    depth_body = extract_function_body(src, "Get-BankExeFilesByDepth")
    chk.check("[int]$MaxDepth = 3" in depth_body, f"{path.name}: depth helper defaults to MaxDepth 3")
    chk.check("New-Object -TypeName System.Collections.Queue" in depth_body, f"{path.name}: depth helper uses BFS queue (PS 5.1 friendly)")
    chk.check("Get-ChildItem -LiteralPath $current -Filter '*.exe' -File" in depth_body, f"{path.name}: depth helper enumerates *.exe files only")
    chk.check("$depth -ge $MaxDepth" in depth_body, f"{path.name}: depth helper stops descending at MaxDepth")
    chk.check("$dirName -match $ExcludeDirRegex" in depth_body, f"{path.name}: depth helper prunes excluded directories")
    chk.check("Get-ChildItem -LiteralPath $current -Directory" in depth_body, f"{path.name}: depth helper traverses child directories")
    chk.check("return @($results)" in depth_body, f"{path.name}: depth helper returns collected EXE paths")

    # ABC service registry dynamic discovery
    abc_svc_body = extract_function_body(src, "Get-AbcServiceInstallDirectory")
    chk.check("'SYSTEM\\CurrentControlSet\\Services\\abcEBService'" in abc_svc_body, f"{path.name}: abcEBService service registry path exact")
    chk.check("OpenSubKey('SYSTEM\\CurrentControlSet\\Services\\abcEBService', $false)" in abc_svc_body, f"{path.name}: abcEBService registry opened read-only")
    chk.check("$sub.GetValue('ImagePath'" in abc_svc_body, f"{path.name}: abcEBService ImagePath read")
    chk.check("DoNotExpandEnvironmentNames" in abc_svc_body, f"{path.name}: ImagePath read without lossy expansion")
    chk.check("StartsWith('\"')" in abc_svc_body and "$text.IndexOf('\"', 1)" in abc_svc_body, f"{path.name}: quoted ImagePath handled")
    chk.check("(?i)^(.*?\\.exe)(\\s|$)" in abc_svc_body, f"{path.name}: unquoted ImagePath .exe boundary parsed")
    chk.check("Split-Path -Path $text -Parent" in abc_svc_body, f"{path.name}: ImagePath parent directory resolved")
    chk.check("Get-AbcServiceInstallDirectory" in exe_body, f"{path.name}: Get-BankGuiExecutables calls abcEBService discovery")
    chk.check("Get-BankExeFilesByDepth -RootDir $abcSvcDir -MaxDepth 3" in exe_body, f"{path.name}: abcEBService parent dir scanned with bounded depth 3")
    chk.check("$abcSvcDir -match '(?i)^[A-Za-z]:\\\\?$'" in exe_body, f"{path.name}: drive-root service dir skipped safely")

    layer_set_body = extract_function_body(src, "Set-HighDpiLayerForExecutable")
    chk.check("if ([bool]$snap.Existed -and [string]$snap.Kind -eq 'String' -and ([string]$snap.Value -match $script:HighDpiLayerToken))" in layer_set_body, f"{path.name}: Set-HighDpiLayerForExecutable skips already-flagged EXEs (idempotent)")
    chk.check("return 'unchanged'" in layer_set_body and "return 'updated'" in layer_set_body, f"{path.name}: Set-HighDpiLayerForExecutable returns unchanged/updated status")
    chk.check("$current -match '^~'" in layer_set_body and "$current + ' GDIDPISCALING DPIUNAWARE'" in layer_set_body, f"{path.name}: existing compatibility flags preserved when appending")
    chk.check("$sub.SetValue($ExePath, $newValue, [Microsoft.Win32.RegistryValueKind]::String)" in layer_set_body, f"{path.name}: Layers entry written as REG_SZ keyed by full EXE path")
    chk.check("Set-HighDpiLayerForExecutable -ExePath $exePath" in apply_code, f"{path.name}: -Apply registers Layers for every discovered bank EXE")
    chk.check("No installed ABC/ICBC/PSBC bank GUI executables discovered" in apply_raw, f"{path.name}: -Apply handles zero discovered EXEs gracefully")

    # ------------------------------------------------------------------
    # 10. CheckOnly health audit
    # ------------------------------------------------------------------
    check_raw = extract_function_body(src, "Invoke-CheckOnly")
    check_code = code_of(check_raw)
    chk.check("C:\\Windows\\SysWOW64\\MSVCP120.dll" in src, f"{path.name}: audit checks C:\\Windows\\SysWOW64\\MSVCP120.dll")
    chk.check("C:\\Windows\\SysWOW64\\MSVCR120.dll" in src, f"{path.name}: audit checks C:\\Windows\\SysWOW64\\MSVCR120.dll")
    chk.check("$script:MinRuntimeDllBytes = 65536" in src, f"{path.name}: 64KB minimum DLL size constant")
    chk.check("[long]$info.Length -le [long]$script:MinRuntimeDllBytes" in check_raw, f"{path.name}: audit fails DLL when size <= 64KB (catches 0-byte corruption)")
    chk.check("$script:ExpectedX86Machine = 0x014C" in src, f"{path.name}: expected PE machine constant 0x014C")
    chk.check("[int]$machine -eq $script:ExpectedX86Machine" in extract_function_body(src, "Get-PeImageInfo"), f"{path.name}: PE machine compared to 0x014C")
    pe_body = extract_function_body(src, "Get-PeImageInfo")
    chk.check("0x5A4D" in pe_body, f"{path.name}: PE audit validates MZ magic 0x5A4D")
    chk.check("0x3C" in pe_body, f"{path.name}: PE audit reads e_lfanew at 0x3C")
    chk.check("0x00004550" in pe_body, f"{path.name}: PE audit validates PE\\0\\0 signature 0x00004550")
    chk.check("$reader.ReadUInt16()" in pe_body and "$reader.ReadInt32()" in pe_body and "$reader.ReadUInt32()" in pe_body, f"{path.name}: PE audit parses DOS/COFF headers via BinaryReader")
    chk.check("-not [bool]$info.ValidPe" in check_raw, f"{path.name}: audit fails invalid PE images")
    chk.check("-not [bool]$info.IsX86" in check_raw, f"{path.name}: audit fails non-x86 DLLs")
    chk.check("Get-PeImageInfo -Path $dllPath" in check_code, f"{path.name}: audit calls Get-PeImageInfo for each runtime DLL")

    chk.check("Get-PowerSchemeUsbSuspend" in check_code and "[int]$usbPower.AC -eq 0 -and [int]$usbPower.DC -eq 0" in check_raw, f"{path.name}: audit checks USB selective suspend AC/DC = 0")
    chk.check("Get-UsbHubPowerInstances" in check_code, f"{path.name}: audit checks MSPower_DeviceEnable hub state")
    chk.check("Get-ServiceBackupSnapshot -Name $svcName" in check_code, f"{path.name}: audit checks service state via CIM snapshot helper")
    chk.check("Get-Process -Name $procName" in check_code, f"{path.name}: audit checks CSIIPowerService process via Get-Process")

    bank_block = extract_array_assignment(src, "BankingServices")
    for svc in ("abcEBService", "ICBC Daemon Service", "OnKey Service _ICBC", "HDZB_Service_PSBC", "PSBCNetSignCNGGuardService"):
        chk.check(f"'{svc}'" in bank_block, f"{path.name}: BankingServices contains '{svc}'")
    chk.check("'CSIIPowerService'" in src, f"{path.name}: CSIIPowerService listed as background process")

    chk.check("Get-PnpDevice -PresentOnly" in check_code, f"{path.name}: audit enumerates attached devices with Get-PnpDevice -PresentOnly")
    pattern_block = src[src.find("$script:UKeyDevicePattern"):src.find("$script:UKeyDevicePattern") + 260]
    for token in ("TENDYRON", "FT", "FEITIAN", "CIDCPSBC", "HDZB", "SMARTCARD", "USBSTOR"):
        chk.check(token in pattern_block, f"{path.name}: U-Key device pattern contains {token}")
    chk.check("$label -match $script:UKeyDevicePattern" in check_code, f"{path.name}: audit matches FriendlyName+InstanceId against U-Key pattern")

    chk.check("Get-EdgeWhitelistState" in check_code and "[bool]$edgeState.Compliant" in check_raw, f"{path.name}: audit checks Edge whitelist compliance")
    chk.check("Get-RegistryValueSnapshot -Hive ([string]$target.Hive)" in check_code, f"{path.name}: audit checks NoDriveTypeAutoRun via snapshot")
    chk.check("Get-BankGuiExecutables" in check_code and "GDIDPISCALING" in check_raw, f"{path.name}: audit checks High-DPI Layers for discovered bank EXEs")
    chk.check("$script:AuditFail -gt 0" in check_raw and "return 1" in check_raw and "return 0" in check_raw, f"{path.name}: audit exit code 1 on drift, 0 when compliant")
    chk.check("Test-Path -LiteralPath $script:BackupPath -PathType Leaf" in check_raw, f"{path.name}: audit reports backup presence read-only")

    banned_in_check = [
        "Set-ItemProperty", "New-ItemProperty", "Remove-ItemProperty", "Set-Service",
        "Start-Service", "Stop-Service", "Restart-Service", "Set-CimInstance",
        "SetValue", "CreateSubKey", "DeleteValue", "DeleteSubKey", "Remove-Item",
        "New-Item", "Stop-Process", "Save-BankBackupFile", "Write-Utf8NoBomFile",
        "Set-PowerSchemeUsbSuspend", "Set-RegistryTargetValue", "Add-EdgeWhitelistPatterns",
        "Set-HighDpiLayerForExecutable", "Restore-RegistryBackupEntry",
        "Restore-EdgeWhitelistSnapshot", "Remove-EmptyRegistryKeyIfCreated",
        "Set-HighDpi", "New-EmptyBankBackup",
    ]
    leaked = [tok for tok in banned_in_check if tok in check_code]
    chk.check(len(leaked) == 0, f"{path.name}: Invoke-CheckOnly body contains ZERO mutating calls", ", ".join(leaked))
    chk.check("/setacvalueindex" not in check_code and "/setdcvalueindex" not in check_code and "/setactive" not in check_code, f"{path.name}: Invoke-CheckOnly never calls powercfg write verbs")
    chk.check("Save-BankBackupFile" not in check_raw, f"{path.name}: Invoke-CheckOnly never saves or touches the backup file")

    for marker in ("[1/9]", "[2/9]", "[3/9]", "[4/9]", "[5/9]", "[6/9]", "[7/9]", "[8/9]", "[9/9]"):
        chk.check(marker in check_raw, f"{path.name}: Invoke-CheckOnly reports 9-section marker {marker}")

    # ------------------------------------------------------------------
    # 10b. Edge Permanent IE Mode read-only audit (v1.1.0)
    # ------------------------------------------------------------------
    chk.check("$script:EdgeIeModePolicyKey = 'SOFTWARE\\Policies\\Microsoft\\Edge'" in src, f"{path.name}: Edge IE Mode policy key exact (SOFTWARE\\Policies\\Microsoft\\Edge)")
    chk.check("$script:EdgeIeModeLevelValueName = 'InternetExplorerIntegrationLevel'" in src, f"{path.name}: IE Mode level value name InternetExplorerIntegrationLevel")
    chk.check("$script:EdgeIeModeSiteListValueName = 'InternetExplorerIntegrationSiteList'" in src, f"{path.name}: IE Mode site list value name InternetExplorerIntegrationSiteList")
    chk.check("$script:EdgeIeModeExpectedLevel = 1" in src, f"{path.name}: IE Mode expected level constant = 1")
    chk.check("$script:EdgeIeModeSiteListFileName = 'edge_ie_sitelist.xml'" in src, f"{path.name}: IE Mode site list filename edge_ie_sitelist.xml")

    ie_state_body = extract_function_body(src, "Get-EdgeIeModeState")
    ie_state_code = code_of(ie_state_body)
    chk.check("Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:EdgeIeModePolicyKey -Name $script:EdgeIeModeLevelValueName" in ie_state_body, f"{path.name}: IE Mode state reads InternetExplorerIntegrationLevel read-only")
    chk.check("Get-RegistryValueSnapshot -Hive 'HKLM' -Key $script:EdgeIeModePolicyKey -Name $script:EdgeIeModeSiteListValueName" in ie_state_body, f"{path.name}: IE Mode state reads InternetExplorerIntegrationSiteList read-only")
    chk.check("[int]$levelSnap.Value -eq [int]$script:EdgeIeModeExpectedLevel" in ie_state_body, f"{path.name}: IE Mode state requires level == 1")
    chk.check("Resolve-LocalPolicyFilePath -RawValue $rawSite" in ie_state_body, f"{path.name}: IE Mode state resolves site list local path")
    chk.check("Test-Path -LiteralPath $localPath -PathType Leaf" in ie_state_body, f"{path.name}: IE Mode state verifies site list file exists on disk")
    chk.check("Configured = $configured" in ie_state_body and "SiteListValid = $siteValid" in ie_state_body, f"{path.name}: IE Mode state reports Configured + SiteListValid")
    for mut in ("SetValue", "CreateSubKey", "DeleteValue", "DeleteSubKey", "Set-ItemProperty", "New-ItemProperty", "Remove-Item", "New-Item"):
        chk.check(mut not in ie_state_code, f"{path.name}: Get-EdgeIeModeState is read-only (no {mut})")

    resolve_body = extract_function_body(src, "Resolve-LocalPolicyFilePath")
    chk.check("file:///" in resolve_body and "file://localhost/" in resolve_body, f"{path.name}: site list resolver handles file:/// and file://localhost/ URIs")
    chk.check("[System.Uri]::UnescapeDataString" in resolve_body, f"{path.name}: site list resolver unescapes percent-encoded URI")
    chk.check("[Environment]::ExpandEnvironmentVariables" in resolve_body, f"{path.name}: site list resolver expands environment variables")

    chk.check("$ieState = Get-EdgeIeModeState" in check_code, f"{path.name}: -CheckOnly calls Get-EdgeIeModeState")
    ie_start = check_raw.find("--- [6/9] Microsoft Edge Permanent IE Mode policy")
    ie_end = check_raw.find("--- [7/9] AutoPlay suppression")
    chk.check(ie_start >= 0 and ie_end > ie_start, f"{path.name}: -CheckOnly has dedicated IE Mode audit section before AutoPlay audit")
    ie_section = check_raw[ie_start:ie_end] if (ie_start >= 0 and ie_end > ie_start) else ""
    chk.check("Write-AuditResult -Status 'PASS'" in ie_section and "Write-AuditResult -Status 'INFO'" in ie_section, f"{path.name}: IE Mode audit is informational PASS/INFO only")
    chk.check("Write-AuditResult -Status 'FAIL'" not in ie_section and "Write-AuditResult -Status 'WARN'" not in ie_section, f"{path.name}: IE Mode audit never fails or warns when unconfigured")
    chk.check("AuditFail" not in ie_section, f"{path.name}: IE Mode audit never increments AuditFail")

    # ------------------------------------------------------------------
    # 11. Banking services convenience switches; -Apply keeps them running
    # ------------------------------------------------------------------
    chk.check("Stop-Service" not in apply_code, f"{path.name}: Invoke-Apply NEVER calls Stop-Service")
    chk.check("Invoke-BankingServicesStop" not in apply_code and "BankingServicesOnly" not in apply_code, f"{path.name}: Invoke-Apply never triggers banking stop switches")
    chk.check("$script:BankingServices" not in apply_code, f"{path.name}: Invoke-Apply never enumerates/restarts bank background services")
    chk.check("-Apply never stops them" in apply_raw or "kept running" in apply_raw, f"{path.name}: Invoke-Apply announces bank services kept running")

    start_body = code_of(extract_function_body(src, "Invoke-BankingServicesStart"))
    stop_body = code_of(extract_function_body(src, "Invoke-BankingServicesStop"))
    chk.check("foreach ($svcName in $script:BankingServices)" in start_body, f"{path.name}: -BankingServicesOnly loops over the 5 banking services")
    chk.check("Start-Service -Name $svcName -ErrorAction Stop" in start_body, f"{path.name}: -BankingServicesOnly starts each service")
    chk.check("foreach ($svcName in $script:BankingServices)" in stop_body, f"{path.name}: -StopBankingServices loops over the 5 banking services")
    chk.check("Stop-Service -Name $svcName -Force -ErrorAction Stop" in stop_body, f"{path.name}: -StopBankingServices stops each service")
    chk.check("if (-not (Test-IsAdministrator))" in start_body and "if (-not (Test-IsAdministrator))" in stop_body, f"{path.name}: both banking switches require Administrator")
    chk.check("if (-not (Test-IsAdministrator))" in extract_function_body(src, "Invoke-Restore"), f"{path.name}: Invoke-Restore requires Administrator")

    # ------------------------------------------------------------------
    # 12. Restore completeness
    # ------------------------------------------------------------------
    restore_raw = extract_function_body(src, "Invoke-Restore")
    restore_code = code_of(restore_raw)
    chk.check("Backup file not found" in restore_raw, f"{path.name}: -Restore fails clearly when backup is missing")
    chk.check("Read-BankBackupFile -Path $script:BackupPath" in restore_code, f"{path.name}: -Restore reads the JSON backup")
    chk.check("Set-PowerSchemeUsbSuspend -ACValue ([int]$ac) -DCValue ([int]$dc)" in restore_code, f"{path.name}: -Restore reverts USB selective suspend AC/DC snapshot")
    chk.check("Set-CimInstance -InputObject $match -ErrorAction Stop" in restore_code, f"{path.name}: -Restore reverts MSPower_DeviceEnable hub states")
    chk.check(restore_code.count("Restore-RegistryBackupEntry -Entry $entry") >= 2, f"{path.name}: -Restore reverts RegistryValues and Layers entries")
    chk.check("Restore-EdgeWhitelistSnapshot -Snapshot $edge" in restore_code, f"{path.name}: -Restore reverts Edge whitelist snapshot")
    chk.check("Remove-EmptyRegistryKeyIfCreated -Entry $entry" in restore_code, f"{path.name}: -Restore cleans up empty keys created by Apply")
    chk.check("Set-Service -Name $svcName -StartupType $startupType" in restore_code, f"{path.name}: -Restore reverts service StartMode")
    chk.check("Start-Service -Name $svcName -ErrorAction Stop" in restore_code and "Stop-Service -Name $svcName -Force -ErrorAction Stop" in restore_code, f"{path.name}: -Restore reverts service Running/Stopped state")

    reg_restore_body = code_of(extract_function_body(src, "Restore-RegistryBackupEntry"))
    chk.check("if ($existed)" in reg_restore_body, f"{path.name}: Restore-RegistryBackupEntry restores original values when they existed")
    chk.check("$sub.DeleteValue($name, $false)" in reg_restore_body, f"{path.name}: Restore-RegistryBackupEntry deletes values that did not exist before")
    chk.check("ConvertTo-RegistryValueKind" in reg_restore_body, f"{path.name}: Restore-RegistryBackupEntry restores original registry value kinds")
    cleanup_body = code_of(extract_function_body(src, "Remove-EmptyRegistryKeyIfCreated"))
    chk.check("if ([bool]$keyExistedRaw) { return $false }" in cleanup_body, f"{path.name}: empty key cleanup only for keys that did not exist before")
    chk.check("$root.DeleteSubKey($keyPath, $false)" in cleanup_body, f"{path.name}: empty created key removed on restore")

    chk.check("[RESULT] RESTORE SUCCESS" in restore_raw, f"{path.name}: Invoke-Restore reports success result")
    chk.check("$failed -gt 0" in restore_raw and "return 1" in restore_raw, f"{path.name}: Invoke-Restore returns non-zero on failures")

    # ------------------------------------------------------------------
    # 13. Misc completeness
    # ------------------------------------------------------------------
    chk.check("PowerShell 5.1 compatible" in src, f"{path.name}: notes state PowerShell 5.1 compatibility")
    chk.check("function Invoke-PowercfgCommand {" in src, f"{path.name}: Invoke-PowercfgCommand helper defined for native powercfg calls")
    chk.check("$ErrorActionPreference = 'Continue'" in extract_function_body(src, "Invoke-PowercfgCommand"), f"{path.name}: native powercfg helper avoids EAP Stop stderr pitfalls")
    for marker in ("[1/6]", "[2/6]", "[3/6]", "[4/6]", "[5/6]", "[6/6]"):
        chk.check(marker in apply_raw, f"{path.name}: Invoke-Apply reports progress marker {marker}")
    chk.check("Write-Host ('[FATAL] ' + $_.Exception.Message)" in src, f"{path.name}: top-level fatal handler present")
    chk.check("3000x2120" in src and "200%" in src, f"{path.name}: header documents 3000x2120 200% DPI target")
    chk.check("Adreno750" in src and "QcomPower" in src, f"{path.name}: header documents Adreno750/QcomPower protection")
    chk.check("idempotent" in src.lower(), f"{path.name}: documents idempotency")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify OptimizeBankEBank.ps1 static correctness")
    default_root = Path(__file__).resolve().parents[2]
    parser.add_argument("--root", default=str(default_root), help="Repository root (SharkyWoA-caihong)")
    args = parser.parse_args()

    root = Path(args.root)
    ps1_path = root / "tools" / "DailyPolish" / "OptimizeBankEBank.ps1"

    chk = Checker()
    print(f"Verifying {ps1_path}")
    verify_ps1(chk, ps1_path)
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())
