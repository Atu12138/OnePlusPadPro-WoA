#!/usr/bin/env python3
"""
verify_adaptive_brightness.py
Static verification suite for tools/DailyPolish/ConfigureAdaptiveBrightness.ps1
(focus: -Disable / -ManualOnly must NEVER disable or stop DisplayEnhancementService,
because Windows 11 24H2/26100 greys out the taskbar Quick Settings brightness
slider when DisplayEnhancementService is disabled/stopped).

Checks:
  1. File / encoding hygiene:
     - file exists, valid UTF-8, pure ASCII (locale/codepage-safe for PS 5.1)
  2. PowerShell syntax hygiene (lexer-aware, handles comments/strings/here-strings):
     - no unterminated strings / block comments / here-strings
     - balanced braces / parens / brackets
     - no PS7-only constructs ('??', '?.', '&&', '||', '?' operator)
  3. CLI surface intact:
     - -CheckOnly, -Restore, -Enable, -Disable with [Alias('ManualOnly')]
     - -Enable and -Disable mutually exclusive + exit code based on FAIL count
  4. -Disable / -ManualOnly keeps CABC knobs on (non-service part):
     - CABCOption set to 0 at GraphicsDrivers
     - FeatureTestControl bit 0x10 (OR-ed into existing DWORD; never creates value)
     - ADAPTBRIGHT AC=0 DC=0 across ALL power schemes + verified
     - VIDEODIM (Dim display after) AC=0 DC=0 across ALL power schemes + verified
  5. DisplayEnhancementService is PROTECTED (never disabled/stopped):
     - Invoke-CabcDisable NEVER calls sc start= disabled / Stop-Service / sc stop
       on $script:CabcServiceName
     - Invoke-CabcDisable restores Disabled -> Manual (demand) via
       Invoke-ServiceStartModeConfig -ScStartValue 'demand' -ExpectedStartMode 'Manual'
     - Invoke-CabcDisable starts the service via Invoke-ServiceEnsureRunning
     - whole script has zero `-ScStartValue 'disabled'` against CabcServiceName
     - header + param docs + runtime summary mention 24H2/26100 Quick Settings slider
  6. -CheckOnly audit clearly reports DisplayEnhancementService protection:
     - StartMode=Disabled branch warns about greyed-out slider + recovery hint
     - Running branch notes it is required for the Win11 brightness slider
  7. Sensor services preserved:
     - SensorServices list still @('SensrSvc', 'SensorService')
     - Invoke-CabcDisable does not touch SensrSvc / SensorService / SensorMonitoringService
     - disable apply branch does not disable SensrSvc / SensorService
  8. Backup / restore compatibility:
     - Get-NewBackupSectionsV2 still snapshots DisplayEnhancementService
     - -Restore path still restores DisplayEnhancementService snapshot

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


def verify_ps1(chk: Checker, path: Path) -> None:
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return

    src = read_text(path)
    code_only, brackets, lex_errors = lex_powershell(src, keep_strings=False)
    no_comments, _, _ = lex_powershell(src, keep_strings=True)

    # --- 1. Encoding and syntax hygiene ---
    raw_bytes = path.read_bytes()
    try:
        raw_bytes.decode("ascii")
        ascii_ok = True
    except UnicodeDecodeError:
        ascii_ok = False
    chk.check(ascii_ok, f"{path.name}: pure ASCII source (locale/codepage-safe for PS 5.1)")
    chk.check(len(lex_errors) == 0, f"{path.name}: no unterminated strings/comments/here-strings", "; ".join(lex_errors))
    ok, err = check_bracket_balance(brackets, {"{": "}", "(": ")", "[": "]"})
    chk.check(ok, f"{path.name}: balanced braces/parens/brackets (lexer-aware)", err)

    # --- 2. PowerShell 5.1 compatibility (no PS6/PS7-only constructs) ---
    for pat, label in [
        (r"\?\?", "null-coalescing (??)"),
        (r"\?\.", "null-conditional (?.)"),
        (r"&&", "pipeline chain (&&)"),
        (r"\|\|", "pipeline chain (||)"),
    ]:
        chk.check(re.search(pat, code_only) is None, f"{path.name}: no PS7 {label}")
    q_count = code_only.count("?")
    chk.check(q_count == 0, f"{path.name}: no '?' operator in executable code", f"{q_count} found")

    # --- 3. CLI surface / modes ---
    required_params = {
        "CheckOnly switch": r"\[switch\]\$CheckOnly\b",
        "Restore switch": r"\[switch\]\$Restore\b",
        "Enable switch": r"\[switch\]\$Enable\b",
        "Disable switch": r"\[switch\]\$Disable\b",
        "Disable [Alias('ManualOnly')]": r"\[Alias\(\s*'ManualOnly'\s*\)\]\s*\[switch\]\$Disable\b",
        "Profile ValidateSet Comfort/Indoor/Outdoor": r"\[ValidateSet\(\s*'Comfort'\s*,\s*'Indoor'\s*,\s*'Outdoor'\s*\)\]",
    }
    for label, pat in required_params.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: param {label}")

    chk.check(
        "$script:ModeConflict = ($script:ModeEnable -and $script:ModeDisable)" in code_only
        and "if ($script:ModeConflict) {" in code_only,
        f"{path.name}: -Enable / -Disable mutual exclusion check present",
    )
    chk.check(
        "if ($script:Counts['FAIL'] -gt 0) {" in src and "exit 1" in code_only and "exit 0" in code_only,
        f"{path.name}: exit code reflects FAIL count",
    )
    chk.check(
        "[CmdletBinding()]\r\nparam(" in src.replace("\n", "\r\n").replace("\r\r\n", "\r\n")
        or re.search(r"\[CmdletBinding\(\)\]\s*param\s*\(", src) is not None,
        f"{path.name}: [CmdletBinding()] param(...) header",
    )

    # --- 4. -Disable / -ManualOnly keeps ADAPTBRIGHT=0 / VIDEODIM=0 / CABC knobs ---
    chk.check(
        "$script:AbGuid = 'fbd9aa66-9553-4097-ba44-ed6e9d65eab8'" in src
        and "$script:DimAfterGuid = '17aaa29b-8b43-4b94-aafe-35f64daaf1ee'" in src,
        f"{path.name}: ADAPTBRIGHT + VIDEODIM power setting GUIDs intact",
    )
    chk.check(
        "$script:FeatureTestControlBit = 0x10" in src,
        f"{path.name}: FeatureTestControl adaptive-contrast disable bit = 0x10",
    )

    set_ab_idx = src.find("$setAbOff = Set-PowerSettingAllSchemes")
    start_idx = src.rfind("if ($script:ModeDisable) {", 0, set_ab_idx) if set_ab_idx != -1 else -1
    end_idx = src.find("\n            } else {", set_ab_idx) if set_ab_idx != -1 else -1
    disable_branch = src[start_idx:end_idx] if start_idx != -1 and end_idx != -1 else ""
    chk.check(len(disable_branch) > 200, f"{path.name}: disable apply branch found (6.2D..6.4D)")
    chk.check(
        "Set-PowerSettingAllSchemes -SettingGuid $script:AbGuid -AcValue 0 -DcValue 0" in disable_branch
        and "Test-PowerSettingAllSchemes -SettingGuid $script:AbGuid -ExpectAc 0 -ExpectDc 0" in disable_branch,
        f"{path.name}: -Disable sets + verifies ADAPTBRIGHT AC=0 DC=0 on ALL power schemes",
    )
    chk.check(
        "Set-PowerSettingAllSchemes -SettingGuid $script:DimAfterGuid -AcValue 0 -DcValue 0" in disable_branch
        and "Test-PowerSettingAllSchemes -SettingGuid $script:DimAfterGuid -ExpectAc 0 -ExpectDc 0" in disable_branch,
        f"{path.name}: -Disable sets + verifies VIDEODIM AC=0 DC=0 on ALL power schemes",
    )
    chk.check(
        "Invoke-CabcDisable" in disable_branch,
        f"{path.name}: -Disable branch invokes Invoke-CabcDisable",
    )

    cabc_body = extract_function_body(src, "Invoke-CabcDisable")
    cabc_code, _, cabc_lex_errs = lex_powershell(cabc_body, keep_strings=False)
    cabc_no_comments, _, _ = lex_powershell(cabc_body, keep_strings=True)
    chk.check(len(cabc_body) > 200 and len(cabc_lex_errs) == 0, f"{path.name}: Invoke-CabcDisable function body extracted cleanly")

    # 4a. CABC registry knobs still applied
    chk.check(
        re.search(r"Set-RegDword\s+-Path\s+\$script:GraphicsDriversKey\s+-Name\s+'CABCOption'\s+-Value\s+0", cabc_no_comments) is not None,
        f"{path.name}: Invoke-CabcDisable still sets CABCOption=0 under GraphicsDrivers",
    )
    chk.check(
        "($val -bor $script:FeatureTestControlBit)" in cabc_code
        and "Set-RegDword -Path $path -Name $script:FeatureTestControlName -Value $newVal" in cabc_code,
        f"{path.name}: Invoke-CabcDisable still OR-s FeatureTestControl bit 0x10 (preserving other bits)",
    )
    chk.check(
        "New-Item" not in cabc_code and "New-ItemProperty" not in cabc_code,
        f"{path.name}: Invoke-CabcDisable never creates FeatureTestControl/CABCOption values from scratch",
    )

    # --- 5. DisplayEnhancementService is PROTECTED: NEVER disabled / stopped ---
    chk.check(
        "$script:CabcServiceName = 'DisplayEnhancementService'" in src,
        f"{path.name}: CabcServiceName = 'DisplayEnhancementService'",
    )
    chk.check(
        re.search(r"Invoke-ServiceStartModeConfig\s+-Name\s+\$script:CabcServiceName\s+-ScStartValue\s+'disabled'", src) is None,
        f"{path.name}: NEVER runs `sc config DisplayEnhancementService start= disabled`",
    )
    chk.check(
        re.search(r"-ScStartValue\s+'disabled'[^\n]*\$script:CabcServiceName", src) is None,
        f"{path.name}: no 'disabled' start value bound to DisplayEnhancementService anywhere",
    )
    chk.check(
        "Stop-Service" not in cabc_code and "sc.exe stop" not in cabc_code and "sc.exe stop" not in cabc_no_comments,
        f"{path.name}: Invoke-CabcDisable never calls Stop-Service / sc.exe stop",
    )
    chk.check(
        "Invoke-ServiceStartModeConfig -Name $script:CabcServiceName -ScStartValue 'demand' -ExpectedStartMode 'Manual'" in cabc_no_comments,
        f"{path.name}: Invoke-CabcDisable restores Disabled -> Manual (sc start= demand) for DisplayEnhancementService",
    )
    chk.check(
        "$svc.StartMode -eq 'Disabled'" in cabc_no_comments,
        f"{path.name}: Invoke-CabcDisable detects previously-disabled DisplayEnhancementService",
    )
    chk.check(
        "Invoke-ServiceEnsureRunning -Name $script:CabcServiceName" in cabc_no_comments,
        f"{path.name}: Invoke-CabcDisable ensures DisplayEnhancementService is Running",
    )
    chk.check(
        "$svc.StartMode -eq 'Manual'" in cabc_no_comments and "$svc.State -eq 'Running'" in cabc_no_comments,
        f"{path.name}: Invoke-CabcDisable reports Manual + Running states as OK",
    )
    chk.check(
        "never disabled" in cabc_no_comments.lower() or "kept enabled" in cabc_no_comments.lower(),
        f"{path.name}: Invoke-CabcDisable output states service is kept enabled (never disabled)",
    )

    # Docs / comments / summary mention the Win11 24H2/26100 brightness slider reason
    header_m = re.search(r"<#[\s\S]*?#>", src)
    header = header_m.group(0) if header_m else ""
    chk.check("DisplayEnhancementService" in header, f"{path.name}: header documents DisplayEnhancementService behavior")
    chk.check(
        re.search(r"24H2/26100", header) is not None and re.search(r"Quick Settings brightness slider", header) is not None,
        f"{path.name}: header explains Win11 24H2/26100 taskbar Quick Settings brightness slider dependency",
    )
    chk.check(
        re.search(r"NEVER disables?", header) is not None or re.search(r"never disabled", header, re.IGNORECASE) is not None,
        f"{path.name}: header states -Disable/-ManualOnly NEVER disables DisplayEnhancementService",
    )
    chk.check(
        "DisplayEnhancementService: PROTECTED, never disabled or stopped." in header,
        f"{path.name}: header section 4 marks DisplayEnhancementService as PROTECTED",
    )
    chk.check(
        re.search(r"stop \+ set StartMode=Disabled", src) is None,
        f"{path.name}: stale 'stop + set StartMode=Disabled' doc text removed",
    )
    chk.check(
        re.search(r"bit 0x10, DisplayEnhancementService\)", src) is None,
        f"{path.name}: stale 'FeatureTestControl bit 0x10, DisplayEnhancementService' disable list removed",
    )
    chk.check(
        'Write-Host "  - DisplayEnhancementService is NEVER disabled or stopped' in src,
        f"{path.name}: runtime summary notes state DisplayEnhancementService is NEVER disabled or stopped",
    )
    chk.check(
        "DisplayEnhancementService is NEVER disabled or stopped (Win11 24H2/26100 needs it for the taskbar Quick" in src,
        f"{path.name}: runtime summary explains 24H2/26100 taskbar Quick Settings slider dependency",
    )
    chk.check(
        "-Disable/-ManualOnly restores StartMode=Manual (demand) and starts it" in src,
        f"{path.name}: runtime summary explains manual recovery of slider",
    )

    # --- 6. -CheckOnly audit reports protection clearly ---
    audit_m = re.search(
        r"\$cabcSvcAudit\s*=\s*Get-ServiceQuickState\s+-Name\s+\$script:CabcServiceName(?P<block>[\s\S]*?)\n\}\n",
        src,
    )
    audit_block = audit_m.group("block") if audit_m else ""
    chk.check(audit_m is not None, f"{path.name}: CheckOnly DisplayEnhancementService audit block found")
    chk.check(
        "$cabcSvcAudit.StartMode -eq 'Disabled'" in audit_block,
        f"{path.name}: CheckOnly flags StartMode=Disabled as a problem",
    )
    chk.check(
        "Add-Result 'WARN'" in audit_block and "greyed out" in audit_block,
        f"{path.name}: CheckOnly warns that Disabled greys out the Win11 brightness slider",
    )
    chk.check(
        "-Disable/-ManualOnly restores Manual + Running" in audit_block and "-Restore" in audit_block,
        f"{path.name}: CheckOnly tells user how to recover (Disable/ManualOnly or Restore)",
    )
    chk.check(
        "State=Running" in audit_block and "required for Win11 Quick Settings brightness slider" in audit_block,
        f"{path.name}: CheckOnly OK branch notes service is required for Win11 brightness slider",
    )
    chk.check(
        "StartMode=Disabled State=Stopped\" -f $script:CabcServiceName)\n}" not in src,
        f"{path.name}: old false-OK branch for Disabled+Stopped removed",
    )

    # --- 7. Sensor services untouched (SensrSvc / SensorService / SensorMonitoringService) ---
    chk.check(
        "$script:SensorServices = @('SensrSvc', 'SensorService')" in src,
        f"{path.name}: SensorServices list still @('SensrSvc', 'SensorService')",
    )
    for svc in ("SensrSvc", "SensorService", "SensorMonitoringService"):
        chk.check(
            svc not in cabc_code and svc not in cabc_no_comments,
            f"{path.name}: Invoke-CabcDisable does not touch {svc}",
        )
    chk.check(
        re.search(r"SensrSvc|SensorService|SensorMonitoringService", disable_branch) is None,
        f"{path.name}: disable apply branch does not disable/stop SensrSvc or SensorService",
    )
    chk.check(
        "SensorMonitoringService" not in code_only,
        f"{path.name}: no nonexistent 'SensorMonitoringService' service referenced",
    )

    # --- 8. Backup / restore compatibility ---
    backup_v2 = extract_function_body(src, "Get-NewBackupSectionsV2")
    chk.check(
        "DisplayEnhancementService = (Get-ServiceQuickState -Name $script:CabcServiceName)" in backup_v2,
        f"{path.name}: backup v2 still snapshots DisplayEnhancementService for -Restore",
    )
    chk.check(
        "Restore-ServiceSnapshot -Name $script:CabcServiceName -Snap $cabcB.DisplayEnhancementService" in code_only,
        f"{path.name}: -Restore path still restores DisplayEnhancementService snapshot",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify ConfigureAdaptiveBrightness.ps1 static correctness")
    default_root = Path(__file__).resolve().parents[2]
    parser.add_argument("--root", default=str(default_root), help="Repository root (SharkyWoA-caihong)")
    args = parser.parse_args()

    root = Path(args.root)
    ps1_path = root / "tools" / "DailyPolish" / "ConfigureAdaptiveBrightness.ps1"

    chk = Checker()
    print(f"Verifying {ps1_path}")
    verify_ps1(chk, ps1_path)
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())
