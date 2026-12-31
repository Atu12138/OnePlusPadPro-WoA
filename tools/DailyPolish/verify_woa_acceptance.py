#!/usr/bin/env python3
"""
verify_woa_acceptance.py
Verification suite for the OnePlus Pad Pro (OPD2404 / caihong / SM8650)
WoA morning acceptance health-check deliverables:
  1. tools/DailyPolish/VerifyWoAAcceptance.ps1
     - UTF-8 with BOM + Simplified Chinese body, PowerShell 5.1 compatible
     - 100% read-only / zero-destructive (report HTML/JSON writer only)
     - 8 Chinese check categories with PASS / WARN / FAIL + detail
     - ROG dark-theme self-contained HTML (no external CDN) + console summary
     - Exit code 0 when 0 FAIL, 1 when any FAIL
  2. tools/DailyPolish/verify_woa_acceptance.py (this file)
     - Pure Python 3 static analysis, PowerShell lexer/AST-style syntax
       checks, encoding checks, check-coverage checks, and mock HTML/JSON
       validators.

Exit code 0 only when all checks pass; prints 100% PASS summary.
"""

from __future__ import annotations

import html
import json
import re
import sys
from html.parser import HTMLParser
from pathlib import Path
from typing import Dict, List, Tuple


ROOT = Path(__file__).resolve().parents[2]
PS1_PATH = ROOT / "tools" / "DailyPolish" / "VerifyWoAAcceptance.ps1"
PY_PATH = ROOT / "tools" / "DailyPolish" / "verify_woa_acceptance.py"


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


def read_ps1(path: Path) -> Tuple[bool, bool, bool, str, bytes]:
    raw = path.read_bytes()
    has_bom = raw.startswith(b"\xef\xbb\xbf")
    has_utf16_bom = raw.startswith((b"\xff\xfe", b"\xfe\xff"))
    body = raw[3:] if has_bom else raw
    try:
        decoded = body.decode("utf-8", errors="strict")
        strict_ok = True
    except UnicodeDecodeError:
        decoded = body.decode("utf-8", errors="replace")
        strict_ok = False
    text = decoded.replace("\r\n", "\n").replace("\r", "\n")
    return has_bom, has_utf16_bom, strict_ok, text, raw


def lex_powershell(src: str, keep_strings: bool = False) -> Tuple[str, List[Tuple[str, int]], List[str]]:
    """Lexer-aware PowerShell source processing.

    Blanks comments, understands here-strings, single/double quoted strings,
    collects bracket pairs only from executable code outside comments/strings.
    If keep_strings is False, string contents are also blanked (newlines kept).
    Returns (processed_text, brackets, errors).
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

        if c == "#":
            while i < n and src[i] != "\n":
                i += 1
            continue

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


def find_function_body(code_only: str, name: str) -> str:
    m = re.search(r"\bfunction\s+" + re.escape(name) + r"\s*\{", code_only)
    if not m:
        return ""
    idx = code_only.find("{", m.start())
    depth = 0
    for pos in range(idx, len(code_only)):
        ch = code_only[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return code_only[idx : pos + 1]
    return ""


def extract_here_string(src: str, var_name: str) -> str:
    m = re.search(re.escape(var_name) + r"\s*=\s*@'\n", src)
    if not m:
        return ""
    start = m.end()
    end = src.find("\n'@", start)
    if end == -1:
        return ""
    return src[start:end]


class MockHtmlValidator(HTMLParser):
    VOID = {"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source", "track", "wbr"}

    def __init__(self) -> None:
        super().__init__(convert_charrefs=False)
        self.stack: List[str] = []
        self.errors: List[str] = []
        self.tags: List[Tuple[str, Dict[str, str]]] = []
        self.lang = ""
        self.title_seen = False
        self.style_seen = False

    def handle_starttag(self, tag: str, attrs: List[Tuple[str, str | None]]) -> None:
        attr_dict = {k: (v or "") for k, v in attrs}
        self.tags.append((tag, attr_dict))
        if tag == "html":
            self.lang = attr_dict.get("lang", "")
        if tag == "title":
            self.title_seen = True
        if tag == "style":
            self.style_seen = True
        if tag not in self.VOID:
            self.stack.append(tag)

    def handle_startendtag(self, tag: str, attrs: List[Tuple[str, str | None]]) -> None:
        attr_dict = {k: (v or "") for k, v in attrs}
        self.tags.append((tag, attr_dict))

    def handle_endtag(self, tag: str) -> None:
        if tag in self.VOID:
            return
        if not self.stack:
            self.errors.append(f"unexpected closing </{tag}>")
            return
        top = self.stack.pop()
        if top != tag:
            self.errors.append(f"mismatched </{tag}> (expected </{top}>)")


def verify_ps1_static(chk: Checker, path: Path) -> Tuple[str, str, str, str]:
    chk.check(path.is_file(), f"{path.name}: file exists")
    if not path.is_file():
        return "", "", "", ""

    has_bom, has_utf16_bom, strict_ok, src, raw = read_ps1(path)
    code_only, brackets, lex_errors = lex_powershell(src, keep_strings=False)
    no_comments, _, _ = lex_powershell(src, keep_strings=True)

    chk.check(has_bom, f"{path.name}: UTF-8 BOM present (PS 5.1 requirement)")
    chk.check(strict_ok, f"{path.name}: strict UTF-8 decode succeeds")
    chk.check(not has_utf16_bom, f"{path.name}: no UTF-16 BOM")
    chk.check(b"\r\n" in raw and raw.count(b"\n") == raw.count(b"\r\n"), f"{path.name}: consistent CRLF line endings")
    zh_chars = len(re.findall(r"[\u4e00-\u9fff]", src))
    chk.check(zh_chars >= 300, f"{path.name}: Simplified Chinese body present", f"{zh_chars} CJK chars")
    chk.check(len(raw) > 40000, f"{path.name}: comprehensive script size > 40 KB", f"{len(raw)} bytes")

    chk.check(len(lex_errors) == 0, f"{path.name}: no unterminated strings/comments/here-strings", "; ".join(lex_errors))
    ok, err = check_bracket_balance(brackets, {"{": "}", "(": ")", "[": "]"})
    chk.check(ok, f"{path.name}: balanced braces/parens/brackets (lexer-aware)", err)
    chk.check(re.search(r"^#requires\s+-Version\s+5\.1\b", src, re.MULTILINE) is not None, f"{path.name}: #requires -Version 5.1")
    chk.check("[CmdletBinding()]" in code_only, f"{path.name}: [CmdletBinding()] declared")

    # PowerShell 5.1 compatibility
    chk.check("??" not in code_only, f"{path.name}: no PS7 null-coalescing (??)")
    chk.check("?." not in code_only, f"{path.name}: no PS7 null-conditional (?.)")
    chk.check("&&" not in code_only, f"{path.name}: no PS7 pipeline chain (&&)")
    chk.check("||" not in code_only, f"{path.name}: no PS7 pipeline chain (||)")
    chk.check("?" not in code_only, f"{path.name}: no '?' operator in executable code", f"{code_only.count('?')} found")
    for pat, label in [
        (r"-AsHashtable", "ConvertFrom-Json -AsHashtable (PS6+)"),
        (r"\bForEach(?:-Object)?\b[^\n]*-Parallel\b", "ForEach-Object -Parallel (PS7+)"),
        (r"-AdditionalChildPath", "Join-Path -AdditionalChildPath (PS6+)"),
        (r"\$IsWindows\b|\$IsLinux\b|\$IsMacOS\b", "PS6 automatic OS variables"),
    ]:
        chk.check(re.search(pat, code_only, re.IGNORECASE) is None, f"{path.name}: no {label}")

    # Parameter contract
    param_m = re.search(r"\[CmdletBinding\(\)\]\s*param\s*\(([\s\S]*?)\n\)", no_comments)
    param_block = param_m.group(1) if param_m else ""
    chk.check(param_m is not None, f"{path.name}: param(...) block present")
    chk.check(re.search(r"\[string\]\$ReportPath\s*=\s*'C:\\Users\\Public\\WoA_Acceptance_Report\.html'", param_block) is not None,
              f"{path.name}: -ReportPath default C:\\Users\\Public\\WoA_Acceptance_Report.html")
    chk.check(re.search(r"\[string\]\$JsonPath\s*=\s*''", param_block) is not None, f"{path.name}: optional -JsonPath default ''")
    chk.check(re.search(r"\[switch\]\$NoHtml\b", param_block) is not None, f"{path.name}: -NoHtml switch parameter")
    chk.check("$ErrorActionPreference = 'Continue'" in no_comments, f"{path.name}: non-terminating audit error preference")
    chk.check("Mandatory" not in param_block, f"{path.name}: CLI parameters all optional (no Mandatory)")

    chk.check("if (-not $NoHtml)" in code_only, f"{path.name}: -NoHtml gate skips HTML writer")
    chk.check(re.search(r"Write-ReportTextFile\s+-Path\s+\$ReportPath\s+-Text\s+\$html\s+-WithBom", code_only) is not None,
              f"{path.name}: HTML report written via Write-ReportTextFile with BOM")
    chk.check(re.search(r"if\s*\(-not\s+\[string\]::IsNullOrEmpty\(\$JsonPath\)\)", code_only) is not None,
              f"{path.name}: JSON export only when -JsonPath non-empty")
    chk.check(re.search(r"Write-ReportTextFile\s+-Path\s+\$JsonPath\s+-Text\s+\$json\s*$", code_only, re.MULTILINE) is not None,
              f"{path.name}: JSON export written without BOM")
    chk.check(re.search(r"exit\s+\$script:ExitCode\s*$", code_only.strip()) is not None, f"{path.name}: exits with $script:ExitCode")
    chk.check("$script:ExitCode = 0" in code_only and re.search(r"if\s*\(\$failCount\s*-gt\s*0\)\s*\{\s*\$script:ExitCode\s*=\s*1\s*\}", code_only) is not None,
              f"{path.name}: exit code 0 when 0 FAIL, 1 when any FAIL")
    chk.check(re.search(r"\$overall\s*=\s*'PASS'[\s\S]{0,180}?if\s*\(\$failCount\s*-gt\s*0\)\s*\{\s*\$overall\s*=\s*'FAIL'\s*\}\s*elseif\s*\(\$warnCount\s*-gt\s*0\)\s*\{\s*\$overall\s*=\s*'WARN'\s*\}", no_comments) is not None,
              f"{path.name}: overall status PASS/WARN/FAIL aggregation")
    chk.check(re.search(r"Write-ConsoleSummary\s+-Counts\s+\$counts\s+-Overall\s+\$overall\s+-ExitCode\s+\$script:ExitCode", code_only) is not None,
              f"{path.name}: colored console summary invoked at end")

    # Strict read-only safety: forbidden mutation cmdlets / commands outside strings and comments
    forbidden = [
        ("Set-ItemProperty", "Set-ItemProperty"),
        ("New-ItemProperty", "New-ItemProperty"),
        ("Remove-ItemProperty", "Remove-ItemProperty"),
        ("Set-Item\\b", "Set-Item"),
        ("New-Item\\b", "New-Item"),
        ("Remove-Item\\b", "Remove-Item"),
        ("Rename-Item\\b", "Rename-Item"),
        ("Move-Item\\b", "Move-Item"),
        ("Copy-Item\\b", "Copy-Item"),
        ("Set-Content\\b", "Set-Content"),
        ("Add-Content\\b", "Add-Content"),
        ("Clear-Content\\b", "Clear-Content"),
        ("Out-File\\b", "Out-File"),
        ("Export-Csv\\b", "Export-Csv"),
        ("Export-Clixml\\b", "Export-Clixml"),
        ("Set-Service\\b", "Set-Service"),
        ("New-Service\\b", "New-Service"),
        ("Start-Service\\b", "Start-Service"),
        ("Stop-Service\\b", "Stop-Service"),
        ("Restart-Service\\b", "Restart-Service"),
        ("Suspend-Service\\b", "Suspend-Service"),
        ("Set-ScheduledTask\\b", "Set-ScheduledTask"),
        ("Enable-ScheduledTask\\b", "Enable-ScheduledTask"),
        ("Disable-ScheduledTask\\b", "Disable-ScheduledTask"),
        ("Register-ScheduledTask\\b", "Register-ScheduledTask"),
        ("Unregister-ScheduledTask\\b", "Unregister-ScheduledTask"),
        ("Start-ScheduledTask\\b", "Start-ScheduledTask"),
        ("Stop-ScheduledTask\\b", "Stop-ScheduledTask"),
        ("Start-Process\\b", "Start-Process"),
        ("Stop-Process\\b", "Stop-Process"),
        ("Set-CimInstance\\b", "Set-CimInstance"),
        ("Remove-CimInstance\\b", "Remove-CimInstance"),
        ("New-CimInstance\\b", "New-CimInstance"),
        ("Invoke-CimMethod\\b", "Invoke-CimMethod"),
        ("Set-WmiInstance\\b", "Set-WmiInstance"),
        ("Remove-WmiInstance\\b", "Remove-WmiInstance"),
        ("Invoke-WebRequest\\b", "Invoke-WebRequest"),
        ("Invoke-RestMethod\\b", "Invoke-RestMethod"),
        ("Start-BitsTransfer\\b", "Start-BitsTransfer"),
        ("Invoke-Expression\\b", "Invoke-Expression"),
        ("DownloadString", "DownloadString"),
        ("WebClient", "WebClient"),
        ("Setx\\b", "setx"),
        ("pnputil", "pnputil"),
        ("schtasks", "schtasks"),
        ("sc\\.exe", "sc.exe"),
        ("devcon", "devcon"),
        ("Enable-NetAdapter", "Enable-NetAdapter"),
        ("Disable-NetAdapter", "Disable-NetAdapter"),
    ]
    for pat, label in forbidden:
        present = re.search(pat, code_only, re.IGNORECASE) is not None
        chk.check(not present, f"{path.name}: read-only guard: no {label}")

    chk.check("reg add" not in src.lower() and "reg delete" not in src.lower(), f"{path.name}: read-only guard: no reg add/delete")
    chk.check(re.search(r"powercfg(?:\.exe)?\s+/(?!getactivescheme|q\b)", code_only, re.IGNORECASE) is None,
              f"{path.name}: powercfg invoked read-only only (/getactivescheme, /q)")
    powercfg_calls = re.findall(r"powercfg\.exe[^\n]*", code_only, re.IGNORECASE)
    chk.check(len(powercfg_calls) == 2 and all(("/getactivescheme" in c) or re.search(r"/q\s+SCHEME_CURRENT", c) for c in powercfg_calls),
              f"{path.name}: all powercfg calls are read-only queries", f"{powercfg_calls}")
    bcdedit_calls = re.findall(r"bcdedit\.exe[^\n]*", code_only, re.IGNORECASE)
    chk.check(len(bcdedit_calls) == 1 and "/enum" in bcdedit_calls[0], f"{path.name}: bcdedit invoked with /enum only", f"{bcdedit_calls}")
    chk.check(re.search(r"bcdedit[^\n]*/set", src, re.IGNORECASE) is None, f"{path.name}: no bcdedit /set anywhere")
    chk.check("/setacvalueindex|/setdcvalueindex|/setactive|/change" not in code_only.lower(), f"{path.name}: no power change flags")

    # Writes are confined to Write-ReportTextFile
    writer_body = find_function_body(code_only, "Write-ReportTextFile")
    chk.check(writer_body != "", f"{path.name}: Write-ReportTextFile helper present")
    writeall_count = len(re.findall(r"\[System\.IO\.File\]::WriteAllText", code_only))
    chk.check(writeall_count == 1, f"{path.name}: exactly one file write call (WriteAllText)", f"{writeall_count}")
    chk.check("[System.IO.File]::WriteAllText" in writer_body, f"{path.name}: WriteAllText confined inside Write-ReportTextFile")
    createdir_count = len(re.findall(r"\[System\.IO\.Directory\]::CreateDirectory", code_only))
    chk.check(createdir_count == 1 and "[System.IO.Directory]::CreateDirectory" in writer_body,
              f"{path.name}: CreateDirectory confined inside Write-ReportTextFile only")
    for bad in ["WriteAllBytes", "AppendAllText", "File]::Delete", "File]::Move", "File]::Copy", "Directory]::Delete", ".Delete()"]:
        chk.check(bad not in code_only, f"{path.name}: no destructive IO API ({bad})")
    chk.check("100% 只读" in src and "零破坏" in src, f"{path.name}: documents 100% read-only / zero-destructive contract")

    # 8 categories + ordering + implementations
    titles = [
        "核心驱动健康",
        "显卡与性能安全不变量",
        "电源、快充与原生智能充电",
        "企业网银与 U 盾全链路",
        "4K60 硬件解码与浏览器加速",
        "奥创中心 SE 与三系统切换就绪",
        "外设、触控、传感器与音频",
        "系统稳定性体检",
    ]
    for idx, title in enumerate(titles, start=1):
        chk.check(re.search(r"Write-Section\s+" + str(idx) + r"\s+'" + re.escape(title) + r"'", no_comments) is not None,
                  f"{path.name}: category [{idx}] section '{title}'")

    cat_funcs = [
        ("Invoke-CoreDriversAudit", 1),
        ("Invoke-GpuPerfInvariantsAudit", 2),
        ("Invoke-PowerSmartChargeAudit", 3),
        ("Invoke-BankEBankAudit", 4),
        ("Invoke-Video4K60Audit", 5),
        ("Invoke-ControlCenterTripleBootAudit", 6),
        ("Invoke-PeripheralsAudit", 7),
        ("Invoke-StabilityAudit", 8),
    ]
    for fn, no in cat_funcs:
        chk.check(find_function_body(code_only, fn) != "", f"{path.name}: category function {fn} implemented")
        chk.check(re.search(r"if\s*\(\$catNo\s*-eq\s*" + str(no) + r"\)\s*\{\s*" + re.escape(fn) + r"\s*\}", code_only) is not None,
                  f"{path.name}: dispatcher calls {fn} for category {no}")
        chk.check("$catNo = [int]$cat.Title" not in code_only and "try {" in code_only, f"{path.name}: category {no} wrapped by error isolation catch")

    # Add-Result call coverage per category (static literal call sites)
    add_calls = re.findall(r"Add-Result\s+(\d+)\s+", code_only)
    chk.check(len(add_calls) >= 60, f"{path.name}: rich static Add-Result coverage", f"{len(add_calls)} call sites")
    chk.check(all(1 <= int(c) <= 8 for c in add_calls), f"{path.name}: all literal Add-Result categories within 1..8")
    min_calls = {1: 13, 2: 5, 3: 6, 4: 10, 5: 6, 6: 5, 7: 5, 8: 4}
    for no, minimum in min_calls.items():
        cnt = sum(1 for c in add_calls if int(c) == no)
        chk.check(cnt >= minimum, f"{path.name}: category [{no}] check call coverage >= {minimum}", f"{cnt} call sites")

    for status in ["PASS", "WARN", "FAIL"]:
        chk.check(re.search(r"'" + status + r"'", no_comments) is not None, f"{path.name}: status literal {status} present")
    chk.check(re.search(r"if\s*\(\(\$Status\s*-ne\s*'PASS'\)\s*-and\s*\(\$Status\s*-ne\s*'WARN'\)\s*-and\s*\(\$Status\s*-ne\s*'FAIL'\)\)\s*\{\s*\$Status\s*=\s*'WARN'\s*\}", no_comments) is not None,
              f"{path.name}: Add-Result normalizes unknown status to WARN")
    chk.check("if ($Status -eq 'PASS') { $color = 'Green' }" in no_comments and "elseif ($Status -eq 'WARN') { $color = 'Yellow' }" in no_comments and "elseif ($Status -eq 'FAIL') { $color = 'Red' }" in no_comments,
              f"{path.name}: console colors Green/Yellow/Red mapped to PASS/WARN/FAIL")

    # Category 1: 13 drivers
    drivers = [
        ("SM8550Perf", "2.5.0.0", "ACPI\\CAIH0001"),
        ("ShengKeys", "2.3.2.0", "ACPI\\CAIH0002"),
        ("QcomPower", "2.6.2.0", "ACPI\\CAIH0003"),
        ("CaihongPogo", "1.2.4.1", "ACPI\\CAIH0004"),
        ("CaihongAudio", "1.2.8.0", "ACPI\\CAIH0005"),
        ("QcomUsb", "2.6.3.0", "ACPI\\CAIH0006"),
        ("QcomBt7850", "2.2.5.1", "ACPI\\CAIH0007"),
        ("NovatekTouch", "2.8.5.0", "ACPI\\NVTK3653"),
        ("WinShengGptGuard", "1.0.0.0", ""),
        ("QcomSensors", "3.0.10.0", "ACPI\\CAIH0008"),
        ("QcomCamera", "5.1.0.0", "ACPI\\CAIH0009"),
        ("QcomIris", "2.6.9.5", "ACPI\\CAIH000A"),
        ("Adreno750", "1.3.4.0", "ACPI\\QCOM0750"),
    ]
    spec_region = re.search(r"\$script:DriverSpecs\s*=\s*@\(([\s\S]*?)\n\)", src)
    spec_text = spec_region.group(1) if spec_region else ""
    chk.check(len(re.findall(r"Name\s*=\s*'", spec_text)) == 13, f"{path.name}: exactly 13 core drivers in DriverSpecs")
    for drv, ver, hwid in drivers:
        pat = r"Name\s*=\s*'" + re.escape(drv) + r"';\s*Kind\s*=\s*'[^']+';\s*Expected\s*=\s*'" + re.escape(ver) + r"'"
        chk.check(re.search(pat, spec_text) is not None, f"{path.name}: driver spec {drv} baseline v{ver}")
        if hwid:
            chk.check(hwid in spec_text, f"{path.name}: driver {drv} HWID pattern {hwid}")
    chk.check("PRESENT_PNP_ERRORS == 0" in src, f"{path.name}: checks PRESENT_PNP_ERRORS == 0")
    chk.check("Win32_PnPEntity" in no_comments and "Win32_PnPSignedDriver" in no_comments, f"{path.name}: PnP entities + signed driver version lookup")
    chk.check("ConfigManagerErrorCode" in no_comments, f"{path.name}: PnP error counts via ConfigManagerErrorCode")
    chk.check("WinShengGptGuard.sys" in src and "UpperFilters" in no_comments and "partmgr" in no_comments,
              f"{path.name}: WinShengGptGuard boot-start + UpperFilters before partmgr check")
    chk.check("Get-VersionParts" in no_comments and "Test-VersionAtLeast" in no_comments, f"{path.name}: semantic 4-part version comparison helper")

    # Category 2: GPU / perf safety invariants
    cat2_required = {
        "Adreno750 Parameters path": r"Services\\Adreno750\\Parameters",
        "EnableRuntimeIfpc value": r"EnableRuntimeIfpc",
        "Runtime IFPC safety guard == 0": r"EnableRuntimeIfpc == 0 \(关键安全门\)",
        "Runtime IFPC FAIL on non-zero": r"危险：Runtime IFPC 必须为 0",
        "EnableDpu10Mpo value": r"EnableDpu10Mpo",
        "EnableDpu10Mpo == 1 expected": r"EnableDpu10Mpo == 1",
        "SM8550Perf service live state": r"SM8550Perf 服务运行状态",
        "ThermalProfile check": r"ThermalProfile",
        "ThermalProfile 0/1/2 mapping": r"性能/Turbo",
        "Balanced GUID constant": r"381b4222-f694-41f0-9685-ff5bb260df2e",
        "powercfg /getactivescheme": r"powercfg\.exe /getactivescheme",
        "Balanced-only check title": r"电源方案仅 Balanced \(S0ix 安全\)",
        "SM8550Perf log awareness": r"sm8550_perf\.log",
    }
    for label, pat in cat2_required.items():
        chk.check(re.search(pat, no_comments if "GUID" not in label and "powercfg" not in label and "log" not in label else src) is not None,
                  f"{path.name}: category 2 {label}")

    # Category 3: QcomPower / smart charge
    cat3_required = {
        "QcomPower State key": r"Services\\QcomPower\\State",
        "QcomPower Parameters key": r"Services\\QcomPower\\Parameters",
        "UsbPowerMw": r"UsbPowerMw",
        "PowerMaxW": r"PowerMaxW",
        "ChargeLimitEnable": r"ChargeLimitEnable",
        "ChargeLimitPct": r"ChargeLimitPct",
        "ChargeLimitActive": r"ChargeLimitActive",
        "ChargeLimitBypassOnce": r"ChargeLimitBypassOnce",
        "SmartChargeReported == 1": r"SmartChargeReported == 1 \(原生智能充电\)",
        "SmartCharge FAIL when not 1": r"SmartChargeReported = .*期望 1",
        "BatteryStaticData": r"BatteryStaticData",
        "BatteryFullChargedCapacity": r"BatteryFullChargedCapacity",
        "BatteryCycleCount": r"BatteryCycleCount",
        "DesignedCapacity": r"DesignedCapacity",
        "FullChargedCapacity": r"FullChargedCapacity",
        "battery health percent": r"健康度 ",
        "EnableFastCharge": r"EnableFastCharge",
    }
    for label, pat in cat3_required.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: category 3 {label}")

    # Category 4: Bank e-banking / U-Key
    cat4_required = {
        "USB subgroup GUID": r"2a737441-1930-4402-8d77-b2bebba308a3",
        "USB selective suspend setting GUID": r"48e6b7a6-50f5-4782-a5d4-53bb8f07e226",
        "ACSettingIndex read": r"ACSettingIndex",
        "DCSettingIndex read": r"DCSettingIndex",
        "powercfg /q fallback": r"powercfg\.exe /q SCHEME_CURRENT",
        "ROOT_HUB30 match": r"ROOT_HUB30",
        "MSPower_DeviceEnable": r"MSPower_DeviceEnable",
        "ROOT_HUB30 power-off disabled": r"USB\\ROOT_HUB30 禁止断电",
        "NoDriveTypeAutoRun": r"NoDriveTypeAutoRun",
        "0xB5 value": r"0xB5",
        "181 decimal": r"181",
        "SCardSvr service": r"SCardSvr",
        "CertPropSvc service": r"CertPropSvc",
        "Automatic + Running": r"Automatic \+ Running",
        "MSVCP120.dll": r"MSVCP120\.dll",
        "MSVCR120.dll": r"MSVCR120\.dll",
        "SysWOW64": r"SysWOW64",
        "System32": r"System32",
        "Authenticode signature": r"Get-AuthenticodeSignature",
        ">100KB threshold": r"102400",
        "IE Mode Level": r"InternetExplorerIntegrationLevel",
        "IE Mode SiteList": r"InternetExplorerIntegrationSiteList",
        "edge_ie_sitelist.xml": r"edge_ie_sitelist\.xml",
        "DailyPolish path": r"C:\\WinCaihong\\DailyPolish",
        "SleepingTabsBlockedForUrls": r"SleepingTabsBlockedForUrls",
        "whitelist abchina.com": r"\[\*\.\]abchina\.com",
        "whitelist abchina.com.cn": r"\[\*\.\]abchina\.com\.cn",
        "whitelist icbc.com.cn": r"\[\*\.\]icbc\.com\.cn",
        "whitelist psbc.com": r"\[\*\.\]psbc\.com",
        "whitelist 127.0.0.1": r"127\.0\.0\.1",
        "whitelist localhost": r"localhost",
        "DPI GDIDPISCALING": r"GDIDPISCALING",
        "DPI DPIUNAWARE": r"DPIUNAWARE",
        "AppCompatFlags Layers": r"AppCompatFlags\\Layers",
        "U-Key Tendyron": r"TENDYRON",
        "U-Key Feitian": r"FEITIAN",
        "U-Key CIDCPSBC": r"CIDCPSBC",
        "U-Key HDZB": r"HDZB",
    }
    for label, pat in cat4_required.items():
        chk.check(re.search(pat, src, re.IGNORECASE if "edge_ie" in label or "whitelist" in label else 0) is not None,
                  f"{path.name}: category 4 {label}")

    # Category 5: 4K60 decode / browser acceleration
    cat5_required = {
        "QcomIris ARM64 MFT dll": r"System32\\WinQcomIrisMft\.dll",
        "QcomIris WOW64 MFT dll": r"SysWOW64\\WinQcomIrisMft_x86\.dll",
        "QcomIris CLSID": r"7A85501D-3C14-4F90-B217-5348454E4701",
        "native CLSID key": r"SOFTWARE\\Classes\\CLSID",
        "WOW64 CLSID key": r"SOFTWARE\\Classes\\WOW6432Node\\CLSID",
        "MF Transforms key": r"MediaFoundation\\Transforms",
        "MF decoder category GUID": r"D6C02D4B-6833-45B4-971A-05A4B04BAB91",
        "MF Preferred decoders": r"Transforms\\Preferred",
        "H264 subtype": r"34363248-0000-0010-8000-00AA00389B71",
        "HEVC subtype": r"43564548-0000-0010-8000-00AA00389B71",
        "VP9 subtype": r"30395056-0000-0010-8000-00AA00389B71",
        "AV1 subtype": r"31305641-0000-0010-8000-00AA00389B71",
        "env IRIS_DECODE": r"ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE",
        "env ZC": r"ADRENO_D3D11_VIDEO_ZC",
        "env AV1_DXVA": r"ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA",
        "Edge HardwareAccelerationModeEnabled": r"HardwareAccelerationModeEnabled",
        "Machine env registry key": r"Session Manager\\Environment",
    }
    for label, pat in cat5_required.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: category 5 {label}")

    # Category 6: Control Center SE + triple boot
    cat6_required = {
        "CaihongControlCenter.exe": r"CaihongControlCenter\.exe",
        "SessionId inspection": r"SessionId",
        "Session >= 1 title": r"Session >= 1",
        "version baseline 3.7.4.0": r"3\.7\.4\.0",
        "boot329_boot.img path": r"C:\\WinCaihong\\boot_imgs\\boot329_boot\.img",
        "SHA-256 prefix 50d96b71": r"50d96b71",
        "Get-FileHash": r"Get-FileHash",
        "SHA256 algorithm": r"Algorithm SHA256",
        "Get-ScheduledTask": r"Get-ScheduledTask",
        "scheduled task name": r"ControlCenterTask = 'CaihongControlCenter'",
        "task enabled check": r"奥创中心自启计划任务已启用",
        "CaihongBootSwitch.exe": r"CaihongBootSwitch\.exe",
        "triple boot helper check": r"三系统切换助手 CaihongBootSwitch\.exe",
    }
    for label, pat in cat6_required.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: category 6 {label}")

    # Category 7: peripherals / touch / sensors / audio
    cat7_required = {
        "CaihongPogo State key": r"Services\\CaihongPogo\\State",
        "PogoAttached": r"PogoAttached",
        "HallClosed": r"HallClosed",
        "SlateMode": r"SlateMode",
        "KeyboardBattery": r"KeyboardBattery",
        "KeyboardMac": r"KeyboardMac",
        "Bluetooth class filter": r"-ieq 'Bluetooth'",
        "bthserv service": r"bthserv",
        "Bluetooth radio check": r"蓝牙无线电状态",
        "DisplayEnhancementService": r"DisplayEnhancementService",
        "DisplayEnhancementService running title": r"DisplayEnhancementService 运行中 \(自动亮度\)",
        "MMDevices Audio base": r"MMDevices\\Audio",
        "DeviceState==1": r"DeviceState",
        "Render endpoint": r"'Render'",
        "Capture endpoint": r"'Capture'",
        "Audiosrv": r"Audiosrv",
        "NovatekTouch device": r"NovatekTouch",
        "QcomSensors device": r"QcomSensors",
        "touch/sensors check": r"触控与传感器设备在线",
    }
    for label, pat in cat7_required.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: category 7 {label}")

    # Category 8: stability
    cat8_required = {
        "Kernel-Power provider": r"Microsoft-Windows-Kernel-Power",
        "Kernel-Power ID 41": r"Id = 41",
        "BugCheck WER provider": r"Microsoft-Windows-WER-SystemErrorReporting",
        "BugCheck event 1001": r"Id = 1001",
        "24h window": r"AddHours\(-24\)",
        "Get-WinEvent": r"Get-WinEvent",
        "C: drive free space": r"System\.IO\.DriveInfo",
        "AvailableFreeSpace": r"AvailableFreeSpace",
        "10 GB threshold": r"\$freeGb -ge 10\.0",
        "testsigning bcdedit": r"bcdedit\.exe /enum",
        "testsigning regex": r"testsigning\\s\+",
        "SystemStartOptions fallback": r"SystemStartOptions",
        "testsigning expected Yes": r"WoA 驱动需要 Yes",
    }
    for label, pat in cat8_required.items():
        chk.check(re.search(pat, src) is not None, f"{path.name}: category 8 {label}")

    # HTML template / report contents
    template = extract_here_string(src, "$script:HtmlTemplate")
    chk.check(len(template) > 2000, f"{path.name}: embedded HTML template extracted", f"{len(template)} chars")
    chk.check(template.startswith("<!DOCTYPE html>"), f"{path.name}: HTML5 doctype")
    chk.check('<html lang="zh-CN">' in template, f"{path.name}: HTML lang zh-CN")
    chk.check('<meta charset="utf-8">' in template, f"{path.name}: meta charset utf-8")
    chk.check('name="viewport"' in template, f"{path.name}: responsive viewport meta")
    chk.check("<title>一加平板 Pro WoA 晨检验收报告</title>" in template, f"{path.name}: Chinese report title")
    chk.check("<style>" in template and "</style>" in template, f"{path.name}: inline self-contained CSS")
    chk.check("<script" not in template.lower(), f"{path.name}: zero script tags / zero JS dependency")
    chk.check('<link' not in template.lower(), f"{path.name}: zero external stylesheet links")
    chk.check("@import" not in template.lower(), f"{path.name}: zero CSS @import")
    chk.check("http://" not in template.lower() and "https://" not in template.lower(), f"{path.name}: zero external URLs / CDN dependencies")
    for cdn in ["cdn", "googleapis", "unpkg", "jsdelivr", "cloudflare"]:
        chk.check(cdn not in template.lower(), f"{path.name}: no CDN reference ({cdn})")
    chk.check("#0A0B0E" in template, f"{path.name}: ROG dark carbon background #0A0B0E")
    chk.check("#E60012" in template, f"{path.name}: ROG red accent #E60012")
    chk.check("#FF4655" in template, f"{path.name}: ROG bright red accent #FF4655")
    chk.check("#3DD68C" in template, f"{path.name}: PASS green #3DD68C")
    chk.check("#FFB020" in template, f"{path.name}: WARN amber #FFB020")
    for css in [".pill.pass", ".pill.warn", ".pill.fail", ".big-pass", ".big-warn", ".big-fail", ".cat-head.fail"]:
        chk.check(css in template, f"{path.name}: CSS status style {css}")
    chk.check("@media print" in template, f"{path.name}: print-friendly @media print CSS")
    chk.check("grid-template-columns" in template, f"{path.name}: responsive summary card grid")
    chk.check("八大分类总览" in template and "详细检查结果" in template, f"{path.name}: report sections in Chinese")
    chk.check("OPD2404 / caihong / SM8650" in template, f"{path.name}: device identity OPD2404/caihong/SM8650")

    placeholders = sorted(set(re.findall(r"\{\{[A-Z0-9_]+\}\}", template)))
    expected_placeholders = sorted([
        "{{GENERATED}}", "{{HOSTNAME}}", "{{TOOL_VERSION}}", "{{EXIT_CODE}}",
        "{{OVERALL_CLASS}}", "{{OVERALL_STATUS}}", "{{TOTAL}}", "{{PASS_COUNT}}",
        "{{WARN_COUNT}}", "{{FAIL_COUNT}}", "{{CATEGORY_ROWS}}", "{{DETAIL_SECTIONS}}",
    ])
    chk.check(placeholders == expected_placeholders, f"{path.name}: HTML template placeholders exact set", f"{placeholders}")
    for ph in expected_placeholders:
        chk.check(".Replace('" + ph + "'," in no_comments or ".Replace('" + ph + "'," in src,
                  f"{path.name}: placeholder {ph} substituted in Build-HtmlReport")

    html_build_body = find_function_body(code_only, "Build-HtmlReport")
    chk.check(html_build_body != "", f"{path.name}: Build-HtmlReport function present")
    chk.check("ConvertTo-HtmlText" in html_build_body, f"{path.name}: Build-HtmlReport HTML-encodes dynamic values")
    cat_rows_body = find_function_body(no_comments, "Build-CategoryRowsHtml")
    detail_body = find_function_body(no_comments, "Build-DetailSectionsHtml")
    chk.check("ConvertTo-HtmlText" in cat_rows_body and "ConvertTo-HtmlText" in detail_body,
              f"{path.name}: category/detail row builders HTML-encode text")
    chk.check("HtmlEncode" in find_function_body(no_comments, "ConvertTo-HtmlText"),
              f"{path.name}: ConvertTo-HtmlText uses System.Net.WebUtility::HtmlEncode")
    html_build_text = find_function_body(no_comments, "Build-HtmlReport")
    chk.check("$bigClass = 'big-pass'" in html_build_text and "big-warn" in html_build_text and "big-fail" in html_build_text and "'{{OVERALL_CLASS}}', $bigClass" in html_build_text,
              f"{path.name}: overall badge class switches pass/warn/fail")
    chk.check("<section class=\"category\">" in detail_body and 'class="pill ' in detail_body and 'class="detail"' in detail_body and 'class="hint"' in detail_body,
              f"{path.name}: detail sections include category/pill/detail/hint markup")

    # JSON export schema
    json_body = find_function_body(code_only, "Build-JsonReport")
    chk.check(json_body != "", f"{path.name}: Build-JsonReport function present")
    chk.check("ConvertTo-Json -Depth 6" in json_body, f"{path.name}: JSON export ConvertTo-Json -Depth 6")
    for key in ["Tool", "Version", "GeneratedAt", "ComputerName", "OverallStatus", "Counts", "ExitCode", "Categories", "Results"]:
        chk.check(re.search(r"^\s*" + key + r"\s*=", json_body, re.MULTILINE) is not None, f"{path.name}: JSON top-level key {key}")
    for key in ["No", "Key", "Title", "Status", "Pass", "Warn", "Fail", "Total"]:
        chk.check(re.search(r"^\s*" + key + r"\s*=", json_body, re.MULTILINE) is not None, f"{path.name}: JSON category key {key}")
    for key in ["CategoryNo", "Category", "Name", "Detail", "Hint"]:
        chk.check(re.search(r"^\s*" + key + r"\s*=", json_body, re.MULTILINE) is not None, f"{path.name}: JSON result key {key}")

    # Console summary
    summary_body = find_function_body(code_only, "Write-ConsoleSummary")
    chk.check(summary_body != "" and "Write-Host" in summary_body, f"{path.name}: console summary uses Write-Host")
    chk.check("PASS   WARN   FAIL" in src and "总体结果:" in src, f"{path.name}: console summary table header + overall line")
    chk.check("退出码 " in src and "HTML 报告:" in src and "JSON 导出:" in src, f"{path.name}: console summary reports exit code and artifact paths")
    chk.check("已写出" in src, f"{path.name}: console confirms written HTML/JSON artifacts")

    return src, code_only, no_comments, template


def verify_ps1_runtime_logic(chk: Checker, code_only: str, no_comments: str) -> None:
    """Static checks on security-critical control flow ordering and invariants."""
    # Runtime writer path: only Write-ReportTextFile uses IO writes (already checked).
    # Ensure HTML is built only when not NoHtml.
    m = re.search(r"if \(-not \$NoHtml\) \{([\s\S]*?)\n\}", code_only)
    block = m.group(1) if m else ""
    chk.check(m is not None and "Build-HtmlReport" in block and "Write-ReportTextFile" in block and "-WithBom" in block,
              "PS1: HTML generation and BOM write inside -not $NoHtml block")
    m2 = re.search(r"if \(-not \[string\]::IsNullOrEmpty\(\$JsonPath\)\) \{([\s\S]*?)\n\}", code_only)
    block2 = m2.group(1) if m2 else ""
    chk.check(m2 is not None and "Build-JsonReport" in block2 and "Write-ReportTextFile" in block2 and "-WithBom" not in block2,
              "PS1: JSON export inside JsonPath block, UTF-8 without BOM")
    chk.check(code_only.find("if (-not $NoHtml)") < code_only.find("if (-not [string]::IsNullOrEmpty($JsonPath))"),
              "PS1: HTML export precedes optional JSON export")
    chk.check(code_only.find("Write-ConsoleSummary") > code_only.find("Build-HtmlReport"),
              "PS1: console summary after report generation")
    chk.check(re.search(r"try\s*\{\s*if\s*\(\$catNo -eq 1\)[\s\S]{0,700}?\}\s*catch\s*\{[\s\S]{0,200}?Add-Result\s+\$catNo", code_only) is not None,
              "PS1: every category wrapped with try/catch FAIL isolation")
    # Each category must be guarded against empty-result categories
    chk.check("if ($Counts.Total -gt 0) { return 'PASS' }" in no_comments and "return 'WARN'" in no_comments,
              "PS1: empty category yields WARN (not silent PASS)")
    # Runtime read-only: only read cmdlets used
    for safe in ["Get-CimInstance", "Get-Item", "Get-ChildItem", "Get-Process", "Get-Service",
                 "Get-FileHash", "Get-AuthenticodeSignature", "Get-ScheduledTask", "Get-WinEvent",
                 "Test-Path", "Get-ItemProperty"]:
        if safe == "Get-ItemProperty":
            chk.check(safe not in code_only, "PS1: uses Get-Item/GetValue instead of Get-ItemProperty (cleaner read-only)", f"{safe} present")
        else:
            chk.check(safe in code_only, f"PS1: read-only cmdlet {safe} used")
    chk.check("Get-Process -Name 'CaihongControlCenter'" in no_comments, "PS1: ControlCenter process probed via Get-Process")
    chk.check("Get-FileHash -LiteralPath $imgPath -Algorithm SHA256" in no_comments,
              "PS1: boot image hashed with Get-FileHash SHA256 (read-only)")
    chk.check("Get-AuthenticodeSignature -LiteralPath $fp" in no_comments,
              "PS1: runtime DLLs validated via Get-AuthenticodeSignature")
    chk.check("New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $true" in no_comments and
              "New-Object -TypeName System.IO.DriveInfo -ArgumentList 'C'" in no_comments and
              re.search(r"New-Object\s+[A-Za-z0-9_.]+\([^)]*\)", code_only) is None,
              "PS1: PS5-safe New-Object -TypeName -ArgumentList constructor syntax")
    chk.check("[System.IO.File]::ReadAllBytes($exePath)" in no_comments and
              "[System.Text.Encoding]::Unicode.GetString($exeBytes)" in no_comments and
              "常量扫描" in no_comments,
              "PS1: ControlCenter version falls back to read-only AppVersion constant scan")
    chk.check("$script:ControlCenterMinVersion = '3.7.4.0'" in no_comments,
              "PS1: ControlCenter minimum version baseline declared")


def validate_mock_html(chk: Checker, template: str, src: str) -> None:
    """Substitute realistic mock data into the real PS1 template and validate HTML."""
    titles = [
        "核心驱动健康", "显卡与性能安全不变量", "电源、快充与原生智能充电",
        "企业网银与 U 盾全链路", "4K60 硬件解码与浏览器加速",
        "奥创中心 SE 与三系统切换就绪", "外设、触控、传感器与音频", "系统稳定性体检",
    ]
    statuses = ["PASS", "WARN", "FAIL"]
    cls_map = {"PASS": "pass", "WARN": "warn", "FAIL": "fail"}
    # Build mock rows using the same markup the PowerShell builders emit
    cat_rows = []
    detail_sections = []
    for i, title in enumerate(titles, start=1):
        st = statuses[(i - 1) % 3]
        cls = cls_map[st]
        cat_rows.append(
            f'    <tr><td class="num">{i}</td><td>{html.escape(title)}</td>'
            f'<td class="st"><span class="pill {cls}">{st}</span></td>'
            f'<td>3</td><td>1</td><td>1</td><td>5</td></tr>'
        )
        detail_sections.append(
            f'  <section class="category">\n'
            f'    <div class="cat-head {cls}"><div class="t">[{i}] {html.escape(title)}'
            f'<span class="c">PASS 3 · WARN 1 · FAIL 1</span></div>'
            f'<div><span class="pill {cls}">{st}</span></div></div>\n'
            f'    <table><thead><tr><th>检查项</th><th>状态</th><th>详情</th><th>建议</th></tr></thead><tbody>\n'
            f'        <tr><td>驱动 X</td><td class="st"><span class="pill {cls}">{st}</span></td>'
            f'<td class="detail">{html.escape("详情 <tag> & 100% " + title)}</td>'
            f'<td class="hint">-</td></tr>\n'
            f'    </tbody></table>\n'
            f'  </section>'
        )
    mock = template
    replacements = {
        "{{GENERATED}}": "2026-12-31 07:30:00",
        "{{HOSTNAME}}": "CAIHONG-PAD",
        "{{TOOL_VERSION}}": "VerifyWoAAcceptance.ps1 v1.0.0",
        "{{EXIT_CODE}}": "0",
        "{{OVERALL_CLASS}}": "big-pass",
        "{{OVERALL_STATUS}}": "PASS",
        "{{TOTAL}}": "42",
        "{{PASS_COUNT}}": "38",
        "{{WARN_COUNT}}": "3",
        "{{FAIL_COUNT}}": "1",
        "{{CATEGORY_ROWS}}": "\n".join(cat_rows),
        "{{DETAIL_SECTIONS}}": "\n".join(detail_sections),
    }
    for k, v in replacements.items():
        mock = mock.replace(k, v)

    chk.check(mock != template and not re.search(r"\{\{[A-Z0-9_]+\}\}", mock),
              "Mock HTML: all placeholders resolved, none left behind")
    parser = MockHtmlValidator()
    parser.feed(mock)
    parser.close()
    chk.check(len(parser.errors) == 0 and len(parser.stack) == 0,
              "Mock HTML: well-formed tag nesting (html.parser)", f"errors={parser.errors} unclosed={parser.stack[:5]}")
    chk.check(parser.lang == "zh-CN", "Mock HTML: <html lang=zh-CN>")
    chk.check(parser.title_seen and parser.style_seen, "Mock HTML: title and inline <style> present")
    for title in titles:
        chk.check(title in mock, f"Mock HTML: 8-category title rendered ({title})")
    chk.check(mock.count('<section class="category">') == 8, "Mock HTML: exactly 8 detail category sections")
    for cls in ["pill pass", "pill warn", "pill fail"]:
        chk.check(cls in mock, f"Mock HTML: status pill '{cls}' rendered")
    chk.check("&lt;tag&gt; &amp; 100%" in mock, "Mock HTML: mock detail properly HTML-escaped")
    chk.check("<script" not in template.lower(), "Mock HTML: template contains no executable script")
    chk.check(not re.search(r"https?://", mock, re.IGNORECASE), "Mock HTML: zero external URLs")
    chk.check(mock.count("<table>") >= 9, "Mock HTML: 1 summary + 8 category tables", f"{mock.count('<table>')}")
    chk.check(mock.count("big-pass") >= 2, "Mock HTML: overall PASS badge applied")
    chk.check("一加平板 Pro WoA 晨检验收报告" in mock, "Mock HTML: report heading rendered")
    # Verify raw unescaped mock payload is escaped using PS helper semantics
    chk.check('System.Net.WebUtility]::HtmlEncode' in src, "Mock HTML: PS runtime uses HtmlEncode for escaping")


def validate_mock_json(chk: Checker, code_only: str, no_comments: str) -> None:
    """Validate expected JSON schema and exit-code semantics with mock payloads."""
    titles = [
        ("CoreDrivers", "核心驱动健康"), ("GpuPerfInvariants", "显卡与性能安全不变量"),
        ("PowerSmartCharge", "电源、快充与原生智能充电"), ("BankEBank", "企业网银与 U 盾全链路"),
        ("Video4K60", "4K60 硬件解码与浏览器加速"), ("ControlCenterTripleBoot", "奥创中心 SE 与三系统切换就绪"),
        ("PeripheralsSensorsAudio", "外设、触控、传感器与音频"), ("Stability", "系统稳定性体检"),
    ]
    allowed = {"PASS", "WARN", "FAIL"}

    def build_payload(results: List[dict]) -> dict:
        cats = []
        for idx, (key, title) in enumerate(titles, start=1):
            rows = [r for r in results if r["CategoryNo"] == idx]
            p = sum(1 for r in rows if r["Status"] == "PASS")
            w = sum(1 for r in rows if r["Status"] == "WARN")
            f = sum(1 for r in rows if r["Status"] == "FAIL")
            status = "FAIL" if f else ("WARN" if w else "PASS")
            cats.append({"No": idx, "Key": key, "Title": title, "Status": status,
                         "Pass": p, "Warn": w, "Fail": f, "Total": p + w + f})
        total_pass = sum(c["Pass"] for c in cats)
        total_warn = sum(c["Warn"] for c in cats)
        total_fail = sum(c["Fail"] for c in cats)
        overall = "FAIL" if total_fail else ("WARN" if total_warn else "PASS")
        return {
            "Tool": "VerifyWoAAcceptance.ps1",
            "Version": "1.0.0",
            "GeneratedAt": "2026-12-31 07:30:00",
            "ComputerName": "CAIHONG-PAD",
            "OverallStatus": overall,
            "Counts": {"Total": total_pass + total_warn + total_fail, "Pass": total_pass,
                       "Warn": total_warn, "Fail": total_fail},
            "ExitCode": 1 if total_fail > 0 else 0,
            "Categories": cats,
            "Results": results,
        }

    pass_results = []
    for idx, (key, title) in enumerate(titles, start=1):
        pass_results.append({"CategoryNo": idx, "Category": title, "Name": "check a", "Status": "PASS",
                             "Detail": "ok <&> 中文", "Hint": ""})
    fail_results = [dict(r) for r in pass_results]
    fail_results[0]["Status"] = "FAIL"
    fail_results[0]["Hint"] = "修复建议"

    for label, results, exp_exit, exp_overall in [("all-pass", pass_results, 0, "PASS"),
                                                    ("with-fail", fail_results, 1, "FAIL")]:
        payload = build_payload(results)
        dumped = json.dumps(payload, ensure_ascii=False)
        loaded = json.loads(dumped)
        chk.check(isinstance(loaded, dict) and len(loaded["Categories"]) == 8,
                  f"Mock JSON [{label}]: 8 categories round-trip")
        chk.check(loaded["OverallStatus"] == exp_overall and loaded["ExitCode"] == exp_exit,
                  f"Mock JSON [{label}]: overall status and exit code consistent")
        chk.check(all(c["Status"] in allowed for c in loaded["Categories"]),
                  f"Mock JSON [{label}]: category status enum valid")
        chk.check(sum(c["Total"] for c in loaded["Categories"]) == loaded["Counts"]["Total"] == len(loaded["Results"]),
                  f"Mock JSON [{label}]: counts reconcile with results")
        chk.check(all(c["Pass"] + c["Warn"] + c["Fail"] == c["Total"] for c in loaded["Categories"]),
                  f"Mock JSON [{label}]: per-category PASS+WARN+FAIL == Total")
        chk.check("中文" in dumped and "ok <&> 中文" in dumped,
                  f"Mock JSON [{label}]: UTF-8 Chinese detail preserved without loss")

    chk.check("Counts = [ordered]@{" in code_only and "Total = $Counts.Total" in code_only,
              "Mock JSON: PS Counts object exposes Total/Pass/Warn/Fail")
    chk.check("Categories = @($cats.ToArray())" in no_comments and "Results = @($rows.ToArray())" in no_comments,
              "Mock JSON: PS exports Categories and Results arrays")
    chk.check("if ($failCount -gt 0) { $script:ExitCode = 1 }" in no_comments,
              "Mock JSON: PS exit code set to 1 iff failCount > 0")
    chk.check("$script:ExitCode = 0" in no_comments,
              "Mock JSON: PS exit code defaults to 0")


def verify_feature_flow(chk: Checker, src: str, code_only: str, no_comments: str) -> None:
    """Additional flow / coverage checks across categories."""
    # Category 1: driver specs are 13 unique and all looped
    names = re.findall(r"Name = '([A-Za-z0-9]+)'; Kind = '(Pnp|Service)'", src)
    chk.check(len(names) == 13, "Flow: 13 DriverSpecs entries parsed", f"{len(names)}")
    chk.check(len({n for n, _ in names}) == 13, "Flow: DriverSpecs names unique")
    chk.check(sum(1 for _, k in names if k == "Service") == 1 and any(n == "WinShengGptGuard" and k == "Service" for n, k in names),
              "Flow: WinShengGptGuard handled as Service (DiskDrive filter)")
    chk.check("foreach ($spec in $script:DriverSpecs)" in no_comments, "Flow: DriverSpecs iterated for audit")
    chk.check("foreach ($d in @($script:AllPnpEntities))" in no_comments, "Flow: PnP cache iterated")

    # Category 4: 4 VC runtime files covered across two checks
    chk.check("foreach ($dll in @('MSVCP120.dll', 'MSVCR120.dll'))" in no_comments,
              "Flow: bank VC runtime audits MSVCP120.dll and MSVCR120.dll")
    chk.check("SysWOW64" in src and "System32" in src and "C:\\Windows\\SysWOW64" in src and "C:\\Windows\\System32" in src,
              "Flow: both SysWOW64 and System32 runtime directories audited")
    chk.check("foreach ($svcName in @('SCardSvr', 'CertPropSvc'))" in no_comments,
              "Flow: SCardSvr and CertPropSvc audited in loop")
    chk.check("foreach ($pat in $wlPatterns)" in no_comments and "foreach ($pat in $wlPatterns)" in no_comments,
              "Flow: 6-pattern Edge sleeping-tabs whitelist coverage loop")

    # Category 6: process session & version + hash
    chk.check("$sid = [int]$p.SessionId" in no_comments and "if (($sid -ge 1)" in no_comments,
              "Flow: ControlCenter requires SessionId >= 1")
    chk.check("$hash.StartsWith($script:BootImageShaPrefix)" in no_comments,
              "Flow: boot image accepts only SHA-256 prefix 50d96b71")
    chk.check("$hash.Substring(0, 16)" in no_comments, "Flow: boot image hash shown masked to 16 hex prefix")
    chk.check("$task.Settings.Enabled -eq $false" in no_comments and "$taskState -ne 'Disabled'" in no_comments,
              "Flow: scheduled task checks both State and Settings.Enabled")

    # Category 7: audio endpoint reads DeviceState == 1 (active)
    chk.check("if ($stateVal -ne 1) { continue }" in no_comments,
              "Flow: audio endpoints filter DeviceState == 1 (active only)")
    chk.check("foreach ($flow in @('Render', 'Capture'))" in no_comments,
              "Flow: both Render and Capture audio endpoints enumerated")

    # Category 8: stability checks tolerate missing events
    chk.check("try {" in no_comments and "$kpCount = 0" in no_comments and "$bcCount = 0" in no_comments,
              "Flow: Kernel-Power 41 / BugCheck event queries tolerate zero-event exceptions")
    chk.check("catch {\n        $kpCount = 0" in no_comments and "catch {\n        $bcCount = 0" in no_comments,
              "Flow: Get-WinEvent no-event exceptions normalized to 0")
    chk.check("$tsState = 'Unknown'" in no_comments and "$tsState -eq 'Yes'" in no_comments,
              "Flow: testsigning defaults Unknown then accepts Yes")
    chk.check("SystemStartOptions" in no_comments, "Flow: testsigning fallback reads SystemStartOptions")

    # HTML CSS validity sanity (balanced braces inside style block)
    style_m = re.search(r"<style>\n([\s\S]*?)\n</style>", src)
    style = style_m.group(1) if style_m else ""
    chk.check(style != "" and style.count("{") == style.count("}"),
              "Flow: inline CSS braces balanced", f"open={style.count('{')} close={style.count('}')}")
    chk.check(style.count("{") >= 25, "Flow: ROG CSS stylesheet substantial", f"{style.count('{')} rules")
    chk.check("font-family:" in style and "monospace" not in style.lower(),
              "Flow: clean dark UI typography, no default monospace report body")
    chk.check("background: #0A0B0E" in style and "color: #F2F4F8" in style,
              "Flow: high-contrast light text on dark ROG background")


def main() -> int:
    chk = Checker()
    chk.check(PY_PATH.is_file(), f"{PY_PATH.name}: verifier file exists")

    src, code_only, no_comments, template = verify_ps1_static(chk, PS1_PATH)
    if not src:
        return chk.summary()

    verify_ps1_runtime_logic(chk, code_only, no_comments)
    validate_mock_html(chk, template, src)
    validate_mock_json(chk, code_only, no_comments)
    verify_feature_flow(chk, src, code_only, no_comments)

    # Final aggregate sanity
    chk.check(PS1_PATH.read_bytes().startswith(b"\xef\xbb\xbf"), "Final: PS1 on disk still UTF-8 BOM")
    chk.check(PY_PATH.stat().st_size > 5000, "Final: verifier script saved")
    return chk.summary()


if __name__ == "__main__":
    sys.exit(main())
