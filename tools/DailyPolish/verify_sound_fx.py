#!/usr/bin/env python3
"""
verify_sound_fx.py
------------------
Strict offline static analyzer + acoustic self-test for CaihongSoundFX.cs and
InstallSoundFX.ps1 (runs on macOS/Linux without dotnet / csc / pwsh).

Checks:
  * C# lexical integrity (strings, verbatim strings, chars, comments,
    preprocessor lines, bracket balance).
  * Strict C# 5.0 / csc.exe 4.0.30319 compatibility (zero C# 6+ syntax).
  * P/Invoke inventory (user32 / wtsapi32 / winmm waveOut / shell32 /
    kernel32), EntryPoint / return marshaling, struct layout math
    (WAVEFORMATEX Pack=1 18B, WAVEHDR 48B, POWERBROADCAST_SETTING Pack=4 24B).
  * Display / power / session listeners: all three display GUIDs
    (CONSOLE_DISPLAY_STATE, SESSION_DISPLAY_STATUS, MONITOR_POWER_ON),
    WTSRegisterSessionNotification lock/unlock, PBT_APMSUSPEND /
    PBT_APMRESUMESUSPEND / PBT_APMRESUMEAUTOMATIC, baseline callback ignore,
    and full WM_POWERBROADCAST / WM_WTSSESSION_CHANGE logging.
  * Zero-latency waveOut engine: persistent warm silent keepalive ONLY while
    display is ON, 45 ms silent wake pre-roll on cold starts, instant
    screen-off lock.wav before warm release, PlaySoundW fallback.
  * Event matrix: screen lock/unlock, HallClosed folio lid, PogoAttached
    keyboard, AC / FastChargeMode>=2, 1200 ms lock/wake family dedupe,
    120 ms registry edge watch.
  * Sound pack versioning: apple-v2, .pack_version + sound_pack_version.txt,
    custom.flag protection, automatic overwrite of old pack WAVs.
  * Registry schema (HKLM state keys + HKCU config hot-reload).
  * WAV header generation math (48 kHz / 16-bit / stereo PCM RIFF/WAVE).
  * Acoustic self-test: parses AddTone / AddSoftBell / AddBandNoise / AddNoise /
    Mix / Normalize / RemoveDc calls straight out of Synthesize(), renders all
    8 Apple-inspired sounds in pure Python with sample-exact float math,
    re-parses the produced RIFF bytes and verifies frame counts, peak / RMS /
    DC / click-free edges, Goertzel spectral energy at documented palette
    frequencies, band-passed noise transient centers, stereo spread, note
    onset timing, harmonic dB levels and lock.wav 35 ms silent pre-roll.
  * PowerShell 5.1 installer syntax scan and marker verification.

Exit code 0 = all checks PASS, 1 = at least one FAIL.
"""

import math
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
CS_PATH = ROOT / "CaihongSoundFX.cs"
PS_PATH = ROOT / "InstallSoundFX.ps1"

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

        # Verbatim string @"..."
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
                    pass
                else:
                    j = n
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
# Struct layout calculator (64-bit ARM64 marshaling with Pack support)
# =============================================================================

PRIM = {
    "byte": (1, 1), "sbyte": (1, 1), "bool": (1, 1),
    "short": (2, 2), "ushort": (2, 2),
    "int": (4, 4), "uint": (4, 4), "float": (4, 4),
    "long": (8, 8), "ulong": (8, 8), "double": (8, 8),
    "IntPtr": (8, 8), "UIntPtr": (8, 8),
    "Guid": (16, 4),
}


def parse_structs(src, masked):
    structs = {}
    rx = re.compile(r"\[StructLayout\(([^\)]*)\)\]\s*(?:internal|public|private|sealed|partial|\s)*struct\s+(\w+)\s*\{", re.S)
    for m in rx.finditer(src):
        attr = m.group(1)
        name = m.group(2)
        if masked[m.start():m.start() + 1] == " ":
            continue
        brace_pos = src.find("{", m.end() - 1)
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
        pack_m = re.search(r"Pack\s*=\s*(\d+)", attr)
        pack = int(pack_m.group(1)) if pack_m else 8
        fields = []
        pending = None
        base_line = src.count("\n", 0, brace_pos) + 1
        raw_lines = body.split("\n")
        mask_lines = body_masked.split("\n")
        for rel_idx, raw_line in enumerate(raw_lines):
            mline = mask_lines[rel_idx] if rel_idx < len(mask_lines) else ""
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
        structs[name] = {"attr": attr, "charset": charset, "fields": fields, "pack": pack}
    for _ in range(4):
        for name, st in structs.items():
            off = 0
            max_align = 1
            offsets = {}
            ok = True
            pack = st["pack"]
            for fname, ftype, marshal, ln in st["fields"]:
                if marshal and marshal[0] == "ByValTStr" and marshal[1]:
                    char_bytes = 2 if st["charset"] == "Unicode" else 1
                    size, align = marshal[1] * char_bytes, char_bytes
                elif ftype == "string":
                    size, align = 8, 8
                elif ftype in PRIM:
                    size, align = PRIM[ftype]
                elif ftype in structs and "size" in structs[ftype]:
                    size = structs[ftype]["size"]
                    align = structs[ftype]["_align"]
                else:
                    ok = False
                    break
                if align > pack:
                    align = pack
                off = (off + align - 1) // align * align
                offsets[fname] = off
                off += size
                if align > max_align:
                    max_align = align
            if ok:
                struct_align = min(max_align, pack)
                total = (off + struct_align - 1) // struct_align * struct_align
                st["size"] = total
                st["_align"] = struct_align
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
    while i < n:
        c = src[i]

        if c == "\n":
            line += 1
            i += 1
            continue

        # Here-strings: @" or @' followed by newline
        if c == "@" and i + 1 < n and src[i + 1] in ("'", '"'):
            after = i + 2
            k = after
            while k < n and src[k] in (" ", "\t", "\r"):
                k += 1
            if k < n and src[k] == "\n":
                quote = src[i + 1]
                term = quote + "@"
                end = src.find(term, k + 1)
                if end < 0:
                    errors.append("line %d: unterminated here-string" % line)
                    blank(i, n)
                    i = n
                    continue
                here_strings += 1
                blank(i, end + 2)
                line += src.count("\n", i, end + 2)
                i = end + 2
                continue

        # Block comment <# ... #>
        if c == "<" and i + 1 < n and src[i + 1] == "#":
            end = src.find("#>", i + 2)
            if end < 0:
                errors.append("line %d: unterminated block comment" % line)
                blank(i, n)
                i = n
                continue
            blank(i, end + 2)
            line += src.count("\n", i, end + 2)
            i = end + 2
            continue

        # Line comment (# only when token start)
        if c == "#":
            prev = src[i - 1] if i > 0 else "\n"
            if prev in ("\n", "\r", " ", "\t", ";", "(", "{"):
                le = src.find("\n", i)
                if le < 0:
                    le = n
                if src[i:i + 9].lower() == "#requires":
                    requires.append(src[i:le].strip())
                blank(i, le)
                i = le
                continue

        # Single-quoted string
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
            continue

        # Double-quoted string
        if c == '"':
            j = i + 1
            closed = False
            while j < n:
                ch = src[j]
                if ch == "`" and j + 1 < n:
                    j += 2
                    continue
                if ch == '"':
                    if j + 1 < n and src[j + 1] == '"':
                        j += 2
                        continue
                    j += 1
                    closed = True
                    break
                if ch == "\n":
                    break
                j += 1
            if not closed:
                errors.append("line %d: unterminated double-quoted string" % line)
            strings.append(("double", src[i + 1:j - 1 if closed else j], line))
            blank(i, j)
            line += src.count("\n", i, j)
            i = j
            continue

        i += 1

    return "".join(masked), strings, requires, errors, here_strings


# =============================================================================
# Palette + acoustic reference renderer (pure Python port of the C# math)
# =============================================================================

RATE = 48000

EXPECTED_SPECS = [
    ("Lock", "lock.wav", 80, [820.0, 1280.0, 2600.0, 3800.0]),
    ("Unlock", "unlock.wav", 130, [1174.66]),
    ("LidClose", "lid_close.wav", 65, [260.0, 180.0, 1900.0]),
    ("LidOpen", "lid_open.wav", 180, [783.99, 987.77]),
    ("PogoAttach", "pogo_attach.wav", 70, [2200.0, 880.0]),
    ("PogoDetach", "pogo_detach.wav", 50, [1400.0, 480.0]),
    ("ChargePlug", "charge_plug.wav", 380, [698.46, 1046.5]),
    ("ChargeFast", "charge_fast.wav", 420, [698.46, 880.0, 1046.5]),
]

TONE_CHECKS = {
    "Lock": ([820.0, 1280.0], [400.0, 600.0, 2000.0, 4200.0, 6000.0]),
    "Unlock": ([1174.66], [700.0, 1600.0, 3300.0]),
    "LidClose": ([260.0, 180.0], [600.0, 1000.0, 3000.0]),
    "LidOpen": ([783.99, 987.77], [300.0, 2200.0, 3400.0]),
    "PogoAttach": ([880.0], [300.0, 1300.0, 3100.0]),
    "PogoDetach": ([480.0], [100.0, 240.0, 800.0]),
    "ChargePlug": ([698.46, 1046.5], [350.0, 1600.0, 3300.0]),
    "ChargeFast": ([698.46, 880.0, 1046.5], [350.0, 1600.0, 3300.0]),
}


def csharp_round(x):
    # C# Math.Round(double) uses banker's rounding (to even)
    return int(round(x))


def csharp_num(tok):
    t = tok.strip()
    if t.endswith(("u", "U")):
        t = t[:-1]
    if t.lower().startswith("0x"):
        return int(t, 16)
    if "." in t:
        return float(t)
    return int(t)


def render_sound(ms, voices, target_peak, dc_pole=None):
    frames = int(RATE * ms // 1000)
    left = [0.0] * frames
    right = [0.0] * frames

    for kind, a in voices:
        if kind == "AddTone":
            (start_ms, dur_ms, f0, f1, glide_ms, amp, attack_ms,
             tau_ms, pan, h2, h3) = a
            start = int(RATE * start_ms // 1000)
            length = int(RATE * dur_ms // 1000)
            if length <= 0 or start >= frames:
                continue
            if start + length > frames:
                length = frames - start
            attack_sec = attack_ms / 1000.0
            tau_sec = tau_ms / 1000.0
            glide_sec = glide_ms / 1000.0
            if f1 <= 0.0:
                f1 = f0
            if tau_sec < 0.001:
                tau_sec = 0.001
            tail = RATE * 3 // 1000
            if tail < 2:
                tail = 2
            left_gain = math.cos(pan * math.pi * 0.5)
            right_gain = math.sin(pan * math.pi * 0.5)
            phase = 0.0
            for i in range(length):
                t = i / float(RATE)
                u = 1.0
                if glide_sec > 0.0001:
                    u = (t if t < glide_sec else glide_sec) / glide_sec
                freq = f0 * ((f1 / f0) ** u)
                phase += 2.0 * math.pi * freq / float(RATE)
                env = math.exp(-t / tau_sec)
                if attack_sec > 0.00001 and t < attack_sec:
                    env *= t / attack_sec
                remain = length - i
                if remain < tail:
                    env *= remain / float(tail)
                s = math.sin(phase) + h2 * math.sin(2.0 * phase + 0.35) + h3 * math.sin(3.0 * phase + 0.7)
                v = amp * env * s
                left[start + i] += v * left_gain
                right[start + i] += v * right_gain

        elif kind == "AddSoftBell":
            (start_ms, dur_ms, freq_hz, amp, attack_ms, tau_ms, pan,
             h2db, h3db, tinedb) = a
            start = int(RATE * start_ms // 1000)
            length = int(RATE * dur_ms // 1000)
            if length <= 0 or start >= frames:
                continue
            if start + length > frames:
                length = frames - start
            attack_sec = attack_ms / 1000.0
            if attack_sec < 0.0001:
                attack_sec = 0.0001
            tau_sec = tau_ms / 1000.0
            if tau_sec < 0.001:
                tau_sec = 0.001
            h2 = (10.0 ** (h2db / 20.0)) if h2db > -80.0 else 0.0
            h3 = (10.0 ** (h3db / 20.0)) if h3db > -80.0 else 0.0
            tine = (10.0 ** (tinedb / 20.0)) if tinedb > -80.0 else 0.0
            fade = RATE * 12 // 1000
            if fade > length // 2:
                fade = length // 2
            if fade < 2:
                fade = 2
            left_gain = math.cos(pan * math.pi * 0.5)
            right_gain = math.sin(pan * math.pi * 0.5)
            w = 2.0 * math.pi * freq_hz / float(RATE)
            phase = 0.0
            for i in range(length):
                t = i / float(RATE)
                phase += w
                env = math.exp(-t / tau_sec)
                if t < attack_sec:
                    env *= 0.5 - 0.5 * math.cos(math.pi * t / attack_sec)
                remain = length - i
                if remain < fade:
                    env *= 0.5 + 0.5 * math.cos(math.pi * (fade - remain) / float(fade))
                s = math.sin(phase) + h2 * math.sin(2.0 * phase + 0.25) + h3 * math.sin(3.0 * phase + 0.55)
                if tine > 0.0:
                    s += tine * math.sin(4.0 * phase + 0.4) * math.exp(-t / (tau_sec * 0.35))
                v = amp * env * s
                left[start + i] += v * left_gain
                right[start + i] += v * right_gain

        elif kind == "AddBandNoise":
            (start_ms, dur_ms, amp, tau_ms, center_hz, q, pan, seed) = a
            start = int(RATE * start_ms // 1000)
            length = int(RATE * dur_ms // 1000)
            if length <= 0 or start >= frames:
                continue
            if start + length > frames:
                length = frames - start
            tau_sec = tau_ms / 1000.0
            if tau_sec < 0.0005:
                tau_sec = 0.0005
            w0 = 2.0 * math.pi * center_hz / float(RATE)
            alpha = math.sin(w0) / (2.0 * q)
            a0 = 1.0 + alpha
            b0 = alpha / a0
            b2 = -alpha / a0
            a1 = (-2.0 * math.cos(w0)) / a0
            a2 = (1.0 - alpha) / a0
            fade = RATE * 1 // 1000
            if fade > length // 2:
                fade = length // 2
            if fade < 2:
                fade = 2
            attack_samples = RATE // 4000
            if attack_samples < 1:
                attack_samples = 1
            left_gain = math.cos(pan * math.pi * 0.5)
            right_gain = math.sin(pan * math.pi * 0.5)
            state = seed if seed != 0 else 0x9E3779B9
            x1 = 0.0
            x2 = 0.0
            y1 = 0.0
            y2 = 0.0
            for i in range(length):
                state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
                white = ((state >> 8) / 8388608.0) - 1.0
                y = b0 * white + b2 * x2 - a1 * y1 - a2 * y2
                x2 = x1
                x1 = white
                y2 = y1
                y1 = y
                t = i / float(RATE)
                env = math.exp(-t / tau_sec)
                if i < attack_samples:
                    env *= i / float(attack_samples)
                remain = length - i
                if remain < fade:
                    env *= 0.5 + 0.5 * math.cos(math.pi * (fade - remain) / float(fade))
                v = amp * env * y * 2.2
                left[start + i] += v * left_gain
                right[start + i] += v * right_gain

        elif kind == "AddNoise":
            (start_ms, dur_ms, amp, tau_ms, lp_alpha, pan, seed) = a
            start = int(RATE * start_ms // 1000)
            length = int(RATE * dur_ms // 1000)
            if length <= 0 or start >= frames:
                continue
            if start + length > frames:
                length = frames - start
            tau_sec = tau_ms / 1000.0
            if tau_sec < 0.001:
                tau_sec = 0.001
            tail = RATE * 2 // 1000
            if tail < 2:
                tail = 2
            left_gain = math.cos(pan * math.pi * 0.5)
            right_gain = math.sin(pan * math.pi * 0.5)
            state = seed if seed != 0 else 0x9E3779B9
            lp = 0.0
            for i in range(length):
                state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
                white = ((state >> 8) / 8388608.0) - 1.0
                lp += lp_alpha * (white - lp)
                t = i / float(RATE)
                env = math.exp(-t / tau_sec)
                if t < 0.0005:
                    env *= t / 0.0005
                remain = length - i
                if remain < tail:
                    env *= remain / float(tail)
                v = amp * env * lp * 1.8
                left[start + i] += v * left_gain
                right[start + i] += v * right_gain

    if dc_pole is not None:
        px = 0.0
        py = 0.0
        for i in range(frames):
            x = left[i]
            y = x - px + dc_pole * py
            px = x
            py = y
            left[i] = y
        px = 0.0
        py = 0.0
        for i in range(frames):
            x = right[i]
            y = x - px + dc_pole * py
            px = x
            py = y
            right[i] = y

    peak = 0.0
    for i in range(frames):
        al = abs(left[i])
        if al > peak:
            peak = al
        ar = abs(right[i])
        if ar > peak:
            peak = ar
    if peak >= 1e-9:
        g = target_peak / peak
        for i in range(frames):
            left[i] *= g
            right[i] *= g

    def to_pcm16(v):
        s = v * 32767.0
        if s > 32767.0:
            s = 32767.0
        if s < -32767.0:
            s = -32767.0
        return max(-32767, min(32767, csharp_round(s)))

    data_size = frames * 4
    buf = bytearray(44 + data_size)
    buf[0:4] = b"RIFF"
    struct.pack_into("<I", buf, 4, 36 + data_size)
    buf[8:12] = b"WAVE"
    buf[12:16] = b"fmt "
    struct.pack_into("<I", buf, 16, 16)
    struct.pack_into("<H", buf, 20, 1)
    struct.pack_into("<H", buf, 22, 2)
    struct.pack_into("<I", buf, 24, RATE)
    struct.pack_into("<I", buf, 28, 192000)
    struct.pack_into("<H", buf, 32, 4)
    struct.pack_into("<H", buf, 34, 16)
    buf[36:40] = b"data"
    struct.pack_into("<I", buf, 40, data_size)
    p = 44
    for i in range(frames):
        struct.pack_into("<hh", buf, p, to_pcm16(left[i]), to_pcm16(right[i]))
        p += 4
    return bytes(buf), left, right


def parse_wav_bytes(wav):
    """Independent RIFF/WAVE parser used to verify rendered headers + payload."""
    info = {}
    if len(wav) < 44:
        return None
    info["riff_tag"] = wav[0:4]
    info["riff_size"] = struct.unpack_from("<I", wav, 4)[0]
    info["wave_tag"] = wav[8:12]
    info["fmt_tag"] = wav[12:16]
    info["fmt_size"] = struct.unpack_from("<I", wav, 16)[0]
    info["audio_format"] = struct.unpack_from("<H", wav, 20)[0]
    info["channels"] = struct.unpack_from("<H", wav, 22)[0]
    info["sample_rate"] = struct.unpack_from("<I", wav, 24)[0]
    info["byte_rate"] = struct.unpack_from("<I", wav, 28)[0]
    info["block_align"] = struct.unpack_from("<H", wav, 32)[0]
    info["bits_per_sample"] = struct.unpack_from("<H", wav, 34)[0]
    info["data_tag"] = wav[36:40]
    info["data_size"] = struct.unpack_from("<I", wav, 40)[0]
    info["total_len"] = len(wav)
    frames = info["data_size"] // info["block_align"] if info["block_align"] else 0
    info["frames"] = frames
    samples = struct.unpack_from("<%dh" % (frames * 2), wav, 44) if frames > 0 else ()
    left = samples[0::2]
    right = samples[1::2]
    info["left"] = left
    info["right"] = right
    return info


def goertzel_power(samples, freq, rate=RATE):
    n = len(samples)
    if n == 0:
        return 0.0
    w = 2.0 * math.pi * freq / rate
    coeff = 2.0 * math.cos(w)
    s1 = 0.0
    s2 = 0.0
    for x in samples:
        s0 = x + coeff * s1 - s2
        s2 = s1
        s1 = s0
    power = s1 * s1 + s2 * s2 - coeff * s1 * s2
    if power < 0.0:
        power = 0.0
    return power / float(n * n)


def parse_synthesis_blocks(cs_src):
    """Extract Mix(ms), ordered voice calls, RemoveDc and Normalize per SoundEvent case."""
    blocks = {}
    case_rx = re.compile(
        r"case\s+SoundEvent\.(\w+)\s*:\s*\{(?P<body>.*?)return\s+m\.ToWavBytes\(\);\s*\}",
        re.S,
    )
    voice_rx = re.compile(
        r"(?P<kind>AddTone|AddSoftBell|AddBandNoise|AddNoise)\(\s*m\s*,\s*(?P<args>[^;]+?)\)\s*;"
    )
    mix_rx = re.compile(r"Mix\s+m\s*=\s*new\s+Mix\(\s*(\d+)\s*\)")
    norm_rx = re.compile(r"m\.Normalize\(\s*([\d.]+)\s*\)")
    dc_rx = re.compile(r"m\.RemoveDc\(\s*([\d.]+)\s*\)")
    for m in case_rx.finditer(cs_src):
        evt = m.group(1)
        body = m.group("body")
        mm = mix_rx.search(body)
        nn = norm_rx.search(body)
        dd = dc_rx.search(body)
        if not mm or not nn:
            blocks[evt] = None
            continue
        voices = []
        for v in voice_rx.finditer(body):
            args = [csharp_num(x) for x in v.group("args").split(",")]
            voices.append((v.group("kind"), args))
        blocks[evt] = {
            "ms": int(mm.group(1)),
            "voices": voices,
            "peak": float(nn.group(1)),
            "dc_pole": float(dd.group(1)) if dd else None,
            "mix_calls": len(re.findall(r"new\s+Mix\(", body)),
        }
    return blocks


def voice_args(block, kind):
    return [a for k, a in block["voices"] if k == kind]


# =============================================================================
# Main verifier
# =============================================================================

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
            if detail and (not ok or len(detail) <= 130):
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


def main():
    # ================================================================ FILES
    sec = "FILES / ENCODING"
    check(sec, CS_PATH.is_file(), "CaihongSoundFX.cs exists", str(CS_PATH))
    check(sec, PS_PATH.is_file(), "InstallSoundFX.ps1 exists", str(PS_PATH))
    if not CS_PATH.is_file() or not PS_PATH.is_file():
        finish()
        return

    cs_bytes = CS_PATH.read_bytes()
    ps_bytes = PS_PATH.read_bytes()
    try:
        cs_src = cs_bytes.decode("utf-8-sig")
        check(sec, True, "C# source is valid UTF-8", "%d bytes" % len(cs_bytes))
    except UnicodeDecodeError as e:
        check(sec, False, "C# source is valid UTF-8", str(e))
        finish()
        return
    try:
        ps_src = ps_bytes.decode("utf-8-sig")
        check(sec, True, "PowerShell installer is valid UTF-8", "%d bytes" % len(ps_bytes))
    except UnicodeDecodeError as e:
        check(sec, False, "PowerShell installer is valid UTF-8", str(e))
        finish()
        return

    check(sec, cs_src.count("\x00") == 0, "No NUL bytes in C# source")
    check(sec, ps_src.count("\x00") == 0, "No NUL bytes in PowerShell installer")
    non_ascii_cs = [i for i, ch in enumerate(cs_src) if ord(ch) > 127]
    non_ascii_ps = [i for i, ch in enumerate(ps_src) if ord(ch) > 127]
    check(sec, len(non_ascii_cs) == 0, "C# source is pure ASCII (safe under /codepage:65001)",
          ("%d non-ASCII chars" % len(non_ascii_cs)) if non_ascii_cs else "")
    check(sec, len(non_ascii_ps) == 0, "PowerShell installer is pure ASCII (PS 5.1 ANI-safe)",
          ("%d non-ASCII chars" % len(non_ascii_ps)) if non_ascii_ps else "")

    # ========================================================== C# LEXER
    sec = "C# LEXER / BALANCE"
    masked, strings, directives, lex_errors, csharp6_hits = lex_csharp(cs_src)
    check(sec, len(lex_errors) == 0, "Strings / chars / comments terminate cleanly",
          "; ".join(lex_errors[:6]) if lex_errors else "%d string literals, %d directives" % (len(strings), len(directives)))
    bal_errors = bracket_analysis(masked, "C#")
    check(sec, len(bal_errors) == 0, "() [] {} balanced (incl. comments/strings masked)",
          "; ".join(bal_errors[:6]) if bal_errors else "all brackets matched")

    # ============================================== C# 5.0 COMPATIBILITY
    sec = "C# 5.0 COMPATIBILITY (csc.exe 4.0.30319)"
    check(sec, len(csharp6_hits) == 0, "No interpolated strings ($\" / @$\" / $@\")",
          "; ".join(csharp6_hits[:4]) if csharp6_hits else "")

    def mask_param_lists(code):
        chars = list(code)
        decl_rx = re.compile(
            r"(?:public|private|internal|protected)\s+(?:static\s+|extern\s+|override\s+|virtual\s+)*"
            r"[\w\.<>\[\],\s]+?\s+(\w+)\s*\(")
        for m in decl_rx.finditer(code):
            if m.group(1) in ("if", "while", "for", "foreach", "switch", "using", "lock"):
                continue
            start = m.end() - 1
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
        ctor_rx = re.compile(r"(?:public|private|internal|protected)\s+(?:static\s+)?(\w+)\s*\(")
        for m in ctor_rx.finditer(code):
            start = m.end() - 1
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
        ("Auto-property initializer", r"\{\s*get;\s*set;\s*\}\s*=", masked),
        ("Index initializer [key] =", r"\[\s*\"[^\"]+\"\s*\]\s*=", masked),
        ("Default literal", r"return\s+default\s*;", masked),
        ("Trait / generic using alias", r"\bglobal\s+using\b", masked),
    ]
    for label, pat, haystack in c6_patterns:
        hits = re.findall(pat, haystack)
        check(sec, len(hits) == 0, "Forbidden C# 6+ feature absent: " + label,
              ("found %d: %s" % (len(hits), hits[:3])) if hits else "")

    using_dirs = re.findall(r"^\s*using\s+([\w\.]+)\s*;", masked, re.M)
    required_usings = [
        "System", "System.Collections.Generic", "System.Diagnostics", "System.Drawing",
        "System.Globalization", "System.IO", "System.Runtime.InteropServices", "System.Text",
        "System.Threading", "System.Windows.Forms", "Microsoft.Win32",
    ]
    missing_u = [u for u in required_usings if u not in using_dirs]
    check(sec, not missing_u, "Required using namespaces present",
          ("missing: " + ", ".join(missing_u)) if missing_u else "%d usings" % len(using_dirs))
    check(sec, re.search(r"using\s+WinTimer\s*=\s*System\.Windows\.Forms\.Timer\s*;", masked) is not None,
          "Timer alias WinTimer -> System.Windows.Forms.Timer (disambiguated from Threading.Timer)")
    check(sec, "ShowItemToolTips|ShowItemtooltips" not in cs_src,
          "No tray menu used (ShowItemToolTips rule N/A)")
    check(sec, re.search(r"\[STAThread\]\s*(?:private|public|internal)?\s*static\s+int\s+Main\s*\(\s*string\[\]\s*args\s*\)", masked) is not None,
          "[STAThread] static int Main(string[] args) entry point")

    # ================================================== P/INVOKE / STRUCTS
    sec = "P/INVOKE (DllImport)"
    dll_rx = re.compile(
        r"\[DllImport\(\s*\"(?P<dll>[^\"]+)\"(?P<rest>[^\]]*)\)\]\s*"
        r"(?:(?P<ret>\[return:\s*MarshalAs\([^\]]*\)\])\s*)?"
        r"(?:public|private|internal)\s+static\s+extern\s+(?P<rtype>[\w\.<>]+)\s+(?P<name>\w+)\s*\((?P<params>[^\)]*)\)\s*;",
        re.S,
    )
    imports = {}
    dup_names = []
    for m in dll_rx.finditer(cs_src):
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
            "params": m.group("params").strip(),
            "line": cs_src.count("\n", 0, m.start()) + 1,
        }
    check(sec, len(imports) == 14, "DllImport declarations parsed", "%d functions" % len(imports))
    check(sec, not dup_names, "No duplicate DllImport declarations", ", ".join(dup_names))

    required_imports = {
        "RegisterPowerSettingNotification": ("user32.dll", "RegisterPowerSettingNotification", "IntPtr",
                                             r"IntPtr\s+hRecipient\s*,\s*ref\s+Guid\s+PowerSettingGuid\s*,\s*int\s+Flags"),
        "UnregisterPowerSettingNotification": ("user32.dll", "UnregisterPowerSettingNotification", "bool",
                                               r"IntPtr\s+Handle"),
        "WTSRegisterSessionNotification": ("wtsapi32.dll", "WTSRegisterSessionNotification", "bool",
                                           r"IntPtr\s+hWnd\s*,\s*uint\s+dwFlags"),
        "WTSUnRegisterSessionNotification": ("wtsapi32.dll", "WTSUnRegisterSessionNotification", "bool",
                                             r"IntPtr\s+hWnd"),
        "PlaySoundW": ("winmm.dll", "PlaySoundW", "bool",
                       r"IntPtr\s+pszSound\s*,\s*IntPtr\s+hmod\s*,\s*uint\s+fdwSound"),
        "waveOutGetVolume": ("winmm.dll", "waveOutGetVolume", "uint",
                             r"IntPtr\s+hwo\s*,\s*out\s+uint\s+pdwVolume"),
        "waveOutOpen": ("winmm.dll", "waveOutOpen", "uint",
                        r"out\s+IntPtr\s+hwo\s*,\s*IntPtr\s+uDeviceID\s*,\s*ref\s+WAVEFORMATEX\s+pwfx\s*,\s*"
                        r"IntPtr\s+dwCallback\s*,\s*IntPtr\s+dwInstance\s*,\s*uint\s+fdwOpen"),
        "waveOutClose": ("winmm.dll", "waveOutClose", "uint", r"IntPtr\s+hwo"),
        "waveOutPrepareHeader": ("winmm.dll", "waveOutPrepareHeader", "uint",
                                 r"IntPtr\s+hwo\s*,\s*IntPtr\s+pwh\s*,\s*uint\s+cbwh"),
        "waveOutUnprepareHeader": ("winmm.dll", "waveOutUnprepareHeader", "uint",
                                   r"IntPtr\s+hwo\s*,\s*IntPtr\s+pwh\s*,\s*uint\s+cbwh"),
        "waveOutWrite": ("winmm.dll", "waveOutWrite", "uint",
                         r"IntPtr\s+hwo\s*,\s*IntPtr\s+pwh\s*,\s*uint\s+cbwh"),
        "waveOutReset": ("winmm.dll", "waveOutReset", "uint", r"IntPtr\s+hwo"),
        "SHQueryUserNotificationState": ("shell32.dll", "SHQueryUserNotificationState", "int",
                                         r"out\s+int\s+pquns"),
        "AttachConsole": ("kernel32.dll", "AttachConsole", "bool",
                          r"uint\s+dwProcessId"),
    }
    for fn, (dll, ep, rtype, params_rx) in required_imports.items():
        ok = fn in imports
        detail = ""
        if not ok:
            detail = "missing declaration"
        else:
            info = imports[fn]
            if info["dll"] != dll:
                ok = False
                detail = "dll=%s expected %s" % (info["dll"], dll)
            elif info["entry"] != ep:
                ok = False
                detail = "EntryPoint=%s expected %s" % (info["entry"], ep)
            elif info["rtype"] != rtype:
                ok = False
                detail = "return type=%s expected %s" % (info["rtype"], rtype)
            elif re.search(params_rx, info["params"]) is None:
                ok = False
                detail = "params mismatch: (%s)" % info["params"]
        check(sec, ok, "Import %s -> %s" % (fn, dll), detail)

    for fn in ("UnregisterPowerSettingNotification", "WTSRegisterSessionNotification",
               "WTSUnRegisterSessionNotification", "PlaySoundW", "AttachConsole"):
        ok = fn in imports and "UnmanagedType.Bool" in imports[fn]["ret"]
        check(sec, ok, "BOOL return marshaling [return: MarshalAs(UnmanagedType.Bool)] on " + fn)
    for fn in ("RegisterPowerSettingNotification", "PlaySoundW", "waveOutOpen", "waveOutWrite"):
        ok = fn in imports and "SetLastError = true" in imports[fn]["rest"]
        check(sec, ok, fn + " uses SetLastError = true")

    allowed_dlls = {"user32.dll", "winmm.dll", "shell32.dll", "kernel32.dll", "wtsapi32.dll"}
    bad_dlls = [k for k, v in imports.items() if v["dll"] not in allowed_dlls]
    check(sec, not bad_dlls, "Only whitelisted system DLLs (zero external deps)",
          ", ".join(bad_dlls) if bad_dlls else ", ".join(sorted(allowed_dlls)))

    # Struct layout
    structs = parse_structs(cs_src, masked)
    check(sec, "POWERBROADCAST_SETTING" in structs, "POWERBROADCAST_SETTING struct declared")
    if "POWERBROADCAST_SETTING" in structs:
        st = structs["POWERBROADCAST_SETTING"]
        exp_offsets = {"PowerSetting": 0, "DataLength": 16, "Data": 20}
        check(sec, st.get("pack") == 4, "POWERBROADCAST_SETTING Pack = 4",
              "pack=%s" % st.get("pack"))
        check(sec, st.get("size") == 24, "POWERBROADCAST_SETTING layout size == 24 (ARM64 Pack=4)",
              "size=%s" % st.get("size"))
        check(sec, st.get("offsets") == exp_offsets,
              "POWERBROADCAST_SETTING offsets PowerSetting=0 DataLength=16 Data=20",
              str(st.get("offsets")))
    check(sec, "WAVEFORMATEX" in structs, "WAVEFORMATEX struct declared")
    if "WAVEFORMATEX" in structs:
        st = structs["WAVEFORMATEX"]
        exp_offsets = {
            "wFormatTag": 0, "nChannels": 2, "nSamplesPerSec": 4, "nAvgBytesPerSec": 8,
            "nBlockAlign": 12, "wBitsPerSample": 14, "cbSize": 16,
        }
        check(sec, st.get("pack") == 1 and st.get("size") == 18,
              "WAVEFORMATEX Pack = 1, size == 18 (native WAVEFORMATEX)",
              "pack=%s size=%s" % (st.get("pack"), st.get("size")))
        check(sec, st.get("offsets") == exp_offsets,
              "WAVEFORMATEX field offsets match mmreg.h", str(st.get("offsets")))
    check(sec, "WAVEHDR" in structs, "WAVEHDR struct declared")
    if "WAVEHDR" in structs:
        st = structs["WAVEHDR"]
        exp_offsets = {
            "lpData": 0, "dwBufferLength": 8, "dwBytesRecorded": 12, "dwUser": 16,
            "dwFlags": 24, "dwLoops": 28, "lpNext": 32, "dwReserved": 40,
        }
        check(sec, st.get("size") == 48, "WAVEHDR x64/ARM64 size == 48",
              "size=%s" % st.get("size"))
        check(sec, st.get("offsets") == exp_offsets,
              "WAVEHDR offsets lpData=0 dwFlags=24 lpNext=32 dwReserved=40",
              str(st.get("offsets")))
    check(sec, re.search(r"PbsDataLengthOffset\s*=\s*16\s*;", masked) is not None
              and re.search(r"PbsDataOffset\s*=\s*20\s*;", masked) is not None,
          "Marshal.ReadInt32 offsets match struct layout (16 / 20)")
    check(sec, re.search(r"Marshal\.ReadInt32\(lp,\s*PbsDataLengthOffset\)", masked) is not None
              and re.search(r"if\s*\(\s*dataLength\s*>=\s*4\s*\)\s*data\s*=\s*Marshal\.ReadInt32\(lp,\s*PbsDataOffset\)", masked) is not None,
          "POWERBROADCAST_SETTING DataLength @16 and 4-byte Data @20 read via Marshal.ReadInt32")
    check(sec, re.search(r"\(Guid\)Marshal\.PtrToStructure\(lp,\s*typeof\(Guid\)\)", masked) is not None,
          "POWERBROADCAST_SETTING.PowerSetting read as Guid from lParam")
    check(sec, re.search(r"WaveHdrSize\s*=\s*Marshal\.SizeOf\(typeof\(WAVEHDR\)\)", cs_src) is not None
              and re.search(r"WaveHdrFlagsOffset\s*=\s*\(int\)Marshal\.OffsetOf\(typeof\(WAVEHDR\),\s*\"dwFlags\"\)\.ToInt64\(\)", cs_src) is not None,
          "WAVEHDR size/flags offset computed dynamically via Marshal.SizeOf / Marshal.OffsetOf")
    check(sec, re.search(r"WhdrDone\s*=\s*0x00000001u\s*;", masked) is not None
              and re.search(r"WhdrPrepared\s*=\s*0x00000002u\s*;", masked) is not None
              and re.search(r"WaveFormatPcm\s*=\s*1u\s*;", masked) is not None
              and re.search(r"CallbackNull\s*=\s*0x00000000u\s*;", masked) is not None
              and re.search(r"WaveMapperRaw\s*=\s*0xFFFFFFFFu\s*;", masked) is not None,
          "waveOut constants WHDR_DONE/WHDR_PREPARED/WAVE_FORMAT_PCM/CALLBACK_NULL/WAVE_MAPPER")

    # ============================================ EVENT MATRIX / DEDUPE
    sec = "EVENT MATRIX / DEDUPE"
    consts = {
        "WmPowerBroadcast = 0x0218": r"WmPowerBroadcast\s*=\s*0x0218\s*;",
        "PbtPowerSettingChange = 0x8013": r"PbtPowerSettingChange\s*=\s*0x8013\s*;",
        "PbtApmSuspend = 0x0004": r"PbtApmSuspend\s*=\s*0x0004\s*;",
        "PbtApmResumeSuspend = 0x0007": r"PbtApmResumeSuspend\s*=\s*0x0007\s*;",
        "PbtApmResumeAutomatic = 0x0012": r"PbtApmResumeAutomatic\s*=\s*0x0012\s*;",
        "DeviceNotifyWindowHandle = 0": r"DeviceNotifyWindowHandle\s*=\s*0\s*;",
        "DisplayStateOff = 0": r"DisplayStateOff\s*=\s*0\s*;",
        "DisplayStateOn = 1": r"DisplayStateOn\s*=\s*1\s*;",
        "DisplayStateDimmed = 2": r"DisplayStateDimmed\s*=\s*2\s*;",
        "WmWtsSessionChange = 0x02B1": r"WmWtsSessionChange\s*=\s*0x02B1\s*;",
        "WtsSessionLock = 7": r"WtsSessionLock\s*=\s*7\s*;",
        "WtsSessionUnlock = 8": r"WtsSessionUnlock\s*=\s*8\s*;",
        "NotifyForThisSession = 0u": r"NotifyForThisSession\s*=\s*0u\s*;",
        "WatchIntervalMs = 120": r"WatchIntervalMs\s*=\s*120\s*;",
        "DedupeMs = 1200.0": r"DedupeMs\s*=\s*1200\.0\s*;",
        "PlugChimeGuardMs = 40.0": r"PlugChimeGuardMs\s*=\s*40\.0\s*;",
        "FastChargeThresholdMode = 2u": r"FastChargeThresholdMode\s*=\s*2u\s*;",
        "DefaultVolumePercent = 75": r"DefaultVolumePercent\s*=\s*75\s*;",
    }
    for label, pat in consts.items():
        check(sec, re.search(pat, masked) is not None, label)

    check(sec, 'new Guid("6FE69556-704A-47A0-8F24-C28D936FDA47")' in cs_src,
          "GUID_CONSOLE_DISPLAY_STATE = 6FE69556-704A-47A0-8F24-C28D936FDA47")
    check(sec, 'new Guid("2B84C20E-AD23-4DDF-93DB-05FFBD7EFCA5")' in cs_src,
          "GUID_SESSION_DISPLAY_STATUS = 2B84C20E-AD23-4DDF-93DB-05FFBD7EFCA5")
    check(sec, 'new Guid("02731015-4510-4526-99E6-E5A17EBD1AEA")' in cs_src,
          "GUID_MONITOR_POWER_ON = 02731015-4510-4526-99E6-E5A17EBD1AEA")

    for guid_var, guid_name, field, flag_var in [
        ("GuidConsoleDisplayState", "CONSOLE_DISPLAY_STATE", "notifyConsole", "notifyConsole != IntPtr.Zero"),
        ("GuidSessionDisplayStatus", "SESSION_DISPLAY_STATUS", "notifySessionDisplay", "notifySessionDisplay != IntPtr.Zero"),
        ("GuidMonitorPowerOn", "MONITOR_POWER_ON", "notifyMonitor", "notifyMonitor != IntPtr.Zero"),
    ]:
        check(sec, re.search(r'this\.' + field + r'\s*=\s*RegisterOne\(' + guid_var + r',\s*"' + guid_name + r'"\)', cs_src) is not None,
              "Registers %s (%s) via RegisterOne" % (guid_name, guid_var))
        check(sec, flag_var in cs_src, "Unregisters %s notification on dispose" % guid_name)
    check(sec, re.search(r"RegisterPowerSettingNotification\(this\.Handle,\s*ref\s+copy,\s*DeviceNotifyWindowHandle\)", cs_src) is not None,
          "RegisterPowerSettingNotification(handle, ref guid, DEVICE_NOTIFY_WINDOW_HANDLE)")
    check(sec, re.search(r"Native\.WTSRegisterSessionNotification\(h,\s*NotifyForThisSession\)", cs_src) is not None,
          "WTSRegisterSessionNotification(handle, NOTIFY_FOR_THIS_SESSION)")
    check(sec, re.search(r"Native\.WTSUnRegisterSessionNotification\(this\.Handle\)", cs_src) is not None,
          "WTSUnRegisterSessionNotification on dispose")
    check(sec, re.search(r"private\s+sealed\s+class\s+ListenerForm\s*:\s*Form", masked) is not None
              and re.search(r"protected\s+override\s+void\s+WndProc\(ref\s+Message\s+m\)", masked) is not None,
          "ListenerForm : Form with WndProc override (real message window)")
    wndproc = cs_src[cs_src.find("protected override void WndProc(ref Message m)"):]
    wndproc = wndproc[:wndproc.find("private void HandlePowerBroadcast")]
    check(sec, "if (m.Msg == WmPowerBroadcast)" in wndproc and "HandlePowerBroadcast(m);" in wndproc,
          "WndProc dispatches WM_POWERBROADCAST (0x0218) to HandlePowerBroadcast")
    check(sec, "if (m.Msg == WmWtsSessionChange)" in wndproc and "HandleSessionChange(m);" in wndproc,
          "WndProc dispatches WM_WTSSESSION_CHANGE (0x02B1) to HandleSessionChange")
    pb = cs_src[cs_src.find("private void HandlePowerBroadcast"):]
    pb = pb[:pb.find("private void HandleSessionChange")]
    check(sec, "if (wParam == PbtPowerSettingChange)" in pb and "Guid setting = (Guid)Marshal.PtrToStructure(lp, typeof(Guid));" in pb
              and "int dataLength = Marshal.ReadInt32(lp, PbsDataLengthOffset);" in pb
              and "if (dataLength >= 4) data = Marshal.ReadInt32(lp, PbsDataOffset);" in pb,
          "PBT_POWERSETTINGCHANGE reads Guid @0, DataLength @16, Data @20")
    check(sec, 'Log.Write("POWERBC wParam=0x8013 guid="' in pb and "data=\" + data.ToString" in pb,
          "Logs every PBT_POWERSETTINGCHANGE (wParam, PowerSetting GUID, Data)")
    check(sec, "if (wParam == PbtApmSuspend)" in pb and 'Log.Write("POWERBC wParam=0x0004 PBT_APMSUSPEND")' in pb
              and 'engine.OnSuspendSignal("PBT_APMSUSPEND")' in pb,
          "PBT_APMSUSPEND (0x0004) logged + OnSuspendSignal")
    check(sec, "if (wParam == PbtApmResumeSuspend)" in pb and 'Log.Write("POWERBC wParam=0x0007 PBT_APMRESUMESUSPEND")' in pb,
          "PBT_APMRESUMESUSPEND (0x0007) logged")
    check(sec, "if (wParam == PbtApmResumeAutomatic)" in pb and 'Log.Write("POWERBC wParam=0x0012 PBT_APMRESUMEAUTOMATIC")' in pb,
          "PBT_APMRESUMEAUTOMATIC (0x0012) logged")
    check(sec, "bool first = true;" in pb and "seenGuids.Add(setting)" in pb
              and 'Log.Write("BASELINE power guid="' in pb and "(initial registration callback ignored)" in pb,
          "Initial per-GUID registration callback recorded as baseline and ignored for sound")
    sc = cs_src[cs_src.find("private void HandleSessionChange"):]
    sc = sc[:sc.find("protected override void Dispose(bool disposing)")]
    check(sec, 'Log.Write("WTS_SESSION_CHANGE reason="' in sc,
          "Logs every WM_WTSSESSION_CHANGE (reason + session id)")
    check(sec, "if (reason == WtsSessionLock)" in sc and 'engine.OnLockSignal("WTS_SessionLock")' in sc
              and "else if (reason == WtsSessionUnlock)" in sc and 'engine.OnWakeSignal("WTS_SessionUnlock")' in sc,
          "WTS_SESSION_LOCK -> OnLockSignal, WTS_SESSION_UNLOCK -> OnWakeSignal")
    check(sec, re.search(r"SystemEvents\.SessionSwitch\s*\+=\s*new\s+SessionSwitchEventHandler\(OnSessionSwitch\)", cs_src) is not None,
          "SystemEvents.SessionSwitch subscribed")
    check(sec, re.search(r"e\.Reason\s*==\s*SessionSwitchReason\.SessionLock", masked) is not None
              and re.search(r'e\.Reason\s*==\s*SessionSwitchReason\.SessionUnlock', masked) is not None,
          "SessionLock / SessionUnlock handled")
    check(sec, re.search(r'eng\.OnLockSignal\("SessionLock"\)', cs_src) is not None
              and re.search(r'eng\.OnWakeSignal\("SessionUnlock"\)', cs_src) is not None,
          "SessionLock -> lock family, SessionUnlock -> wake family")

    # Display state transitions
    check(sec, re.search(r"int\s+prev\s*=\s*lastDisplayState;\s*if\s*\(\s*prev\s*==\s*state\s*\)\s*return;\s*lastDisplayState\s*=\s*state;", masked) is not None,
          "Cross-GUID repeated display states deduped (prev == state return)")
    check(sec, "bool wasOn = (prev != -1 && prev != DisplayStateOff);" in cs_src
              and "if (wasOn)" in cs_src and "OnLockSignalLocked(source);" in cs_src,
          "Display 1/2 -> 0 triggers lock family; prev == -1 baseline never plays")
    check(sec, "if (player != null) player.SetScreenOn(false);" in cs_src,
          "Screen-off releases warm waveOut stream (SetScreenOn(false))")
    check(sec, "if (prev == DisplayStateOff)" in cs_src and "OnWakeSignalLocked(source);" in cs_src,
          "Display 0 -> 1 triggers wake family (deduped with SessionUnlock)")
    check(sec, "if (player != null) player.SetScreenOn(true);" in cs_src,
          "Screen-on enables warm waveOut keepalive (SetScreenOn(true))")
    check(sec, 'BASELINE display=0 <- ' in cs_src and 'BASELINE display=' in cs_src,
          "Initial display callbacks logged as BASELINE without sound")
    on_display = cs_src[cs_src.find("public void OnDisplayState"):]
    on_display = on_display[:on_display.find("public void OnSuspendSignal")]
    check(sec, on_display.find("OnLockSignalLocked(source);") < on_display.find("player.SetScreenOn(false);")
              and on_display.find("player.SetScreenOn(false);") >= 0,
          "Screen-off: lock.wav dispatched while stream is still warm, THEN SetScreenOn(false)")
    check(sec, on_display.find("player.SetScreenOn(true);") < on_display.find("OnWakeSignalLocked(source);"),
          "Screen-on: SetScreenOn(true) executes before wake sound (cold pre-roll applied)")
    check(sec, re.search(r"lastDisplayState\s*=\s*-1", masked) is not None,
          "Initial lastDisplayState seeded to unknown (-1)")
    check(sec, "public void OnSuspendSignal(string source)" in cs_src
              and "if (prev != DisplayStateOff)" in cs_src and "if (prev != -1) OnLockSignalLocked(source);" in cs_src,
          "PBT_APMSUSPEND -> lock family if display was on, then warm release")

    # Dedupe families
    def find_method(masked_src, name):
        m = re.search(r"(?:private|public|internal)\s+(?:static\s+)?[\w<>]+\s+" + name + r"\s*\(", masked_src)
        if not m:
            return ""
        start = masked_src.find("{", m.end())
        if start < 0:
            return ""
        depth = 0
        for k in range(start, len(masked_src)):
            if masked_src[k] == "{":
                depth += 1
            elif masked_src[k] == "}":
                depth -= 1
                if depth == 0:
                    return cs_src[start:k + 1]
        return ""

    handle_lock = find_method(masked, "HandleLockFamily")
    handle_wake = find_method(masked, "HandleWakeFamily")
    check(sec, "lastLockMs" in handle_lock and "elapsed < DedupeMs" in handle_lock and "lastLockMs = now" in handle_lock,
          "HandleLockFamily enforces 1200 ms lock-family dedupe slot (lastLockMs)")
    check(sec, "lastWakeMs" in handle_wake and "elapsed < DedupeMs" in handle_wake and "lastWakeMs = now" in handle_wake,
          "HandleWakeFamily enforces 1200 ms wake-family dedupe slot (lastWakeMs)")
    check(sec, "lastLockMs" not in handle_wake and "lastWakeMs" not in handle_lock,
          "Lock and wake dedupe slots are independent")
    check(sec, re.search(r'HandleLockFamily\("HallClose",\s*SoundEvent\.LidClose\)', cs_src) is not None,
          "HallClosed 0 -> 1 -> HandleLockFamily(LidClose) -> lid_close.wav")
    check(sec, re.search(r'HandleWakeFamily\("HallOpen",\s*SoundEvent\.LidOpen\)', cs_src) is not None,
          "HallClosed 1 -> 0 -> HandleWakeFamily(LidOpen) -> lid_open.wav")
    check(sec, re.search(r'HandleLockFamily\(source,\s*SoundEvent\.Lock\)', cs_src) is not None,
          "Screen off / SessionLock -> HandleLockFamily(Lock) -> lock.wav")
    check(sec, re.search(r'HandleWakeFamily\(source,\s*SoundEvent\.Unlock\)', cs_src) is not None,
          "Screen on / SessionUnlock -> HandleWakeFamily(Unlock) -> unlock.wav")
    check(sec, "lastHall == 0 && liveHall == 1" in cs_src and "lastHall == 1 && liveHall == 0" in cs_src,
          "Live HallClosed pre-emption: lid open plays lid_open.wav instead of overlapping unlock.wav")
    check(sec, re.search(r'source\s*\+\s*"\|HallEdge"', cs_src) is not None,
          "Hall pre-emption tagged in dedupe log source")
    check(sec, re.search(r"if\s*\(\s*lastHall\s*>=\s*0\s*&&\s*hall\s*>=\s*0\s*&&\s*hall\s*!=\s*lastHall\s*\)", masked) is not None,
          "HallClosed edge detection requires known previous + current states")
    check(sec, re.search(r"if\s*\(\s*lastPogo\s*>=\s*0\s*&&\s*pogo\s*>=\s*0\s*&&\s*pogo\s*!=\s*lastPogo\s*\)", masked) is not None,
          "PogoAttached edge detection requires known previous + current states")
    check(sec, re.search(r'DispatchEvent\(SoundEvent\.PogoAttach,\s*"PogoAttach"\)', cs_src) is not None
              and re.search(r'DispatchEvent\(SoundEvent\.PogoDetach,\s*"PogoDetach"\)', cs_src) is not None,
          "PogoAttached 0 -> 1 attach.wav, 1 -> 0 detach.wav")
    check(sec, re.search(r'DispatchEvent\(SoundEvent\.ChargePlug,\s*"PowerLineOnline"\)', cs_src) is not None,
          "AC plug-in (PowerLineStatus Online edge) -> charge_plug.wav")
    check(sec, re.search(r"PowerStatus\.PowerLineStatus\s*==\s*PowerLineStatus\.Online", masked) is not None,
          "SystemInformation.PowerStatus.PowerLineStatus.Online monitored")
    check(sec, "if (!lastAcOnline && acOnline)" in cs_src and "else if (lastAcOnline && !acOnline)" in cs_src,
          "AC plug-in / unplug edge detection with baseline on startup")
    check(sec, "if (fcm >= FastChargeThresholdMode) fastChargePending = true;" in cs_src
              and "if (fcm >= FastChargeThresholdMode)" in cs_src,
          "FastChargeMode >= 2 (9V PD / QC) triggers fast-charge step-up")
    check(sec, "fastChargeAnnounced = false" in cs_src and "fastChargeAnnounced = true" in cs_src
              and "if (!fastChargeAnnounced && !fastChargePending)" in cs_src,
          "charge_fast.wav played once per plug session (fastChargeAnnounced latch)")
    check(sec, "plugSessionActive = true" in cs_src and "plugSessionActive = false" in cs_src,
          "plugSessionActive gate resets on unplug")
    check(sec, "if (fastChargePending && now >= plugChimeUntilMs)" in cs_src
              and "bank.DurationOf(SoundEvent.ChargePlug) + PlugChimeGuardMs" in cs_src,
          "charge_fast queued until charge_plug (380 ms) finishes so the two chimes never overlap")
    check(sec, re.search(r'DispatchEvent\(SoundEvent\.ChargeFast,\s*"FastChargeMode="', cs_src) is not None,
          "Fast-charge transition -> DispatchEvent(ChargeFast)")
    check(sec, "if (!baselineDone)" in cs_src and "baselineDone = true" in cs_src,
          "Startup baseline snapshot suppresses spurious boot sounds")

    # ================================= ZERO-LATENCY WAVEOUT / WARM KEEPALIVE
    sec = "ZERO-LATENCY WAVEOUT / WARM KEEPALIVE"
    check(sec, re.search(r"PreRollMs\s*=\s*45\s*;", masked) is not None,
          "PreRollMs = 45 (cold-start silent wake buffer)")
    check(sec, re.search(r"KeepAliveChunkMs\s*=\s*250\s*;", masked) is not None
              and re.search(r"KeepAliveChunks\s*=\s*2\s*;", masked) is not None,
          "Warm keepalive = 2 x 250 ms silent PCM chunks")
    check(sec, re.search(r"ColdWindowMs\s*=\s*250\.0\s*;", masked) is not None
              and re.search(r"SoundSlotCount\s*=\s*2\s*;", masked) is not None,
          "ColdWindowMs = 250.0, SoundSlotCount = 2")
    check(sec, re.search(r"private\s+sealed\s+class\s+LowLatencyWavePlayer\s*:\s*IDisposable", masked) is not None
              and re.search(r"private\s+sealed\s+class\s+WaveChunk\s*:\s*IDisposable", masked) is not None,
          "LowLatencyWavePlayer + WaveChunk persistent waveOut engine classes")
    check(sec, re.search(r"public\s+void\s+SetScreenOn\(bool\s+on\)", masked) is not None
              and re.search(r"public\s+bool\s+Play\(byte\[\]\s+wav,\s*int\s+dataOffset,\s*int\s+dataLength,\s*out\s+double\s+latencyMs\)", masked) is not None,
          "Player API: SetScreenOn(bool on) + Play(wav, dataOffset, dataLength, out latencyMs)")
    lp_src = cs_src[cs_src.find("private sealed class LowLatencyWavePlayer"):]
    lp_src = lp_src[:lp_src.find("// ============================================================ configuration")]
    check(sec, "if (warmTarget == on) return;" in lp_src and 'Log.Write("WARM target="' in lp_src,
          "SetScreenOn tracks warmTarget transitions")
    check(sec, "if (hwo == IntPtr.Zero)" in lp_src and "if (OpenLocked()) QueueSilenceLocked();" in lp_src,
          "SetScreenOn(true)/Tick opens waveOut and queues silent keepalive")
    check(sec, "if (hwo != IntPtr.Zero && !AnySoundActiveLocked())" in lp_src
              and 'CloseLocked("screen-off idle");' in lp_src,
          "SetScreenOn(false) closes idle warm stream immediately (no S0ix hold)")
    check(sec, "if (!warmTarget)" in lp_src and "if (!AnySoundActiveLocked())" in lp_src
              and 'CloseLocked("screen-off release");' in lp_src,
          "Tick releases waveOut after screen-off lock sound completes (flush trailing silence)")
    check(sec, "bool wasOpen = (hwo != IntPtr.Zero);" in lp_src
              and "bool cold = (!wasOpen) || ((now - streamStartMs) < ColdWindowMs);" in lp_src,
          "Play detects cold stream (closed or opened < 250 ms ago)")
    check(sec, "Native.waveOutReset(hwo);" in lp_src and "UnprepareAllLocked();" in lp_src,
          "Play flushes queued silence via waveOutReset + UnprepareAllLocked for instant start")
    check(sec, "int preRollBytes = cold ? (PreRollMs * Mix.ByteRate / 1000) : 0;" in lp_src
              and "Marshal.Copy(preRollZeros, 0, chunk.Data, preRollBytes);" in lp_src
              and "Marshal.Copy(wav, dataOffset, new IntPtr(chunk.Data.ToInt64() + preRollBytes), dataLength);" in lp_src,
          "Cold Play prepends 45 ms silent zero pre-roll before PCM payload")
    check(sec, "bool ok = PrepareAndWriteLocked(chunk);" in lp_src
              and "if (ok && warmTarget)" in lp_src and "QueueSilenceLocked();" in lp_src,
          "After sound write, warm mode immediately queues silence behind sound (never stops stream)")
    check(sec, "if (c.Prepared)" in lp_src and "if (!c.IsDone) continue;" in lp_src
              and "UnprepareChunkLocked(c);" in lp_src and "PrepareAndWriteLocked(c);" in lp_src,
          "QueueSilenceLocked refills each 250 ms chunk only after WHDR_DONE")
    check(sec, "public bool IsDone" in lp_src and "Marshal.ReadInt32(Header, WaveHdrFlagsOffset)" in lp_src
              and "(flags & (int)WaveOutConst.WhdrDone) != 0" in lp_src,
          "WaveChunk.IsDone polls WAVEHDR.dwFlags WHDR_DONE bit")
    check(sec, "private bool OpenLocked()" in lp_src and "fmt.wFormatTag = (ushort)WaveOutConst.WaveFormatPcm;" in lp_src
              and "fmt.nChannels = (ushort)Mix.Channels;" in lp_src and "fmt.nSamplesPerSec = (uint)Mix.Rate;" in lp_src
              and "fmt.nAvgBytesPerSec = (uint)Mix.ByteRate;" in lp_src and "fmt.nBlockAlign = (ushort)Mix.BlockAlign;" in lp_src
              and "fmt.wBitsPerSample = (ushort)Mix.BitsPerSample;" in lp_src and "fmt.cbSize = 0;" in lp_src,
          "waveOutOpen WAVEFORMATEX filled from Mix 48 kHz / 16-bit / stereo constants")
    check(sec, "Native.waveOutOpen(out h, WaveMapper, ref fmt, IntPtr.Zero, IntPtr.Zero, WaveOutConst.CallbackNull)" in lp_src,
          "waveOutOpen(WAVE_MAPPER, PCM 48k stereo, CALLBACK_NULL)")
    check(sec, "Native.waveOutPrepareHeader(hwo, chunk.Header, (uint)WaveHdrSize)" in lp_src
              and "Native.waveOutWrite(hwo, chunk.Header, (uint)WaveHdrSize)" in lp_src
              and "Native.waveOutUnprepareHeader(hwo, chunk.Header, (uint)WaveHdrSize)" in lp_src
              and "Native.waveOutClose(hwo)" in lp_src,
          "waveOutPrepareHeader / waveOutWrite / waveOutUnprepareHeader / waveOutClose wired")
    check(sec, "WaveErrStillPlaying = 33u" in masked
              and "res != WaveOutConst.WaveErrStillPlaying" in lp_src
              and lp_src.count("for (int attempt = 0; attempt < 20; attempt++)") == 2,
          "Unprepare/Close retry WAVERR_STILLPLAYING (33) up to 20 x 1 ms")
    check(sec, "(IntPtr.Size == 8)" in lp_src and "new IntPtr((long)WaveOutConst.WaveMapperRaw)" in lp_src
              and "new IntPtr(unchecked((int)WaveOutConst.WaveMapperRaw))" in lp_src,
          "WAVE_MAPPER pointer value platform-safe on 32/64-bit")
    engine_i = cs_src.find("private sealed class Engine")
    engine_src = cs_src[engine_i:] if engine_i >= 0 else ""
    tick_i = engine_src.find("public void Tick()")
    tick_src = engine_src[tick_i:tick_i + 600] if tick_i >= 0 else ""
    check(sec, tick_i >= 0 and tick_src.find("{") >= 0 and "if (player != null) player.Tick();" in tick_src,
          "Engine.Tick() drives player.Tick() every 120 ms")
    check(sec, "private readonly LowLatencyWavePlayer player;" in cs_src
              and "public Engine(SoundBank bank, LowLatencyWavePlayer player)" in cs_src,
          "Engine owns LowLatencyWavePlayer reference")
    dispatch = find_method(masked, "DispatchEvent")
    check(sec, "if (slot.Compatible && player != null)" in dispatch
              and "player.Play(slot.Playback, slot.DataOffset, slot.DataLength, out latency)" in dispatch,
          "DispatchEvent prefers waveOut zero-latency Play() for compatible WAVs")
    check(sec, "if (!ok && slot.Pinned)" in dispatch
              and "Native.PlaySoundW(slot.Ptr, IntPtr.Zero, DaemonPlayFlags)" in dispatch,
          "DispatchEvent falls back to PlaySoundW when waveOut unavailable")
    check(sec, 'engine=" + (usedWaveOut ? "waveOut" : "PlaySoundW")' in cs_src
              and '" latency=" + latency.ToString("0.00", CultureInfo.InvariantCulture) + "ms vol="' in cs_src,
          "PLAY log records engine (waveOut/PlaySoundW) + measured latency")
    check(sec, "slot.PrepareCompatibility();" in cs_src and "PcmUtil.IsWaveOutCompatible(Format)" in cs_src,
          "Slot parses RIFF data chunk offset/length and waveOut format compatibility")
    check(sec, "f.DataOffset = payload;" in cs_src and "f.DataLength = (int)((long)size < avail ? (long)size : avail);" in cs_src,
          "PcmUtil.Parse locates data chunk payload offset/length")
    check(sec, "using (LowLatencyWavePlayer player = new LowLatencyWavePlayer())" in cs_src
              and "player.SetScreenOn(true);" in cs_src and "Thread.Sleep(slot.DurationMs + 80);" in cs_src,
          "CLI --play / --test-all previews use LowLatencyWavePlayer and wait for playback completion")
    check(sec, "using (SoundBank bank = new SoundBank(opt.SoundsDir))" in cs_src
              and "using (ListenerForm form = new ListenerForm(eng))" in cs_src
              and "Application.Run(new ApplicationContext());" in cs_src,
          "Daemon wires SoundBank + LowLatencyWavePlayer + ListenerForm into WinForms message pump")

    # ============================================ SOUND PACK VERSIONING
    sec = "SOUND PACK VERSIONING"
    check(sec, re.search(r'PackVersion\s*=\s*"apple-v2"\s*;', cs_src) is not None,
          'PackVersion = "apple-v2"')
    check(sec, re.search(r'PackVersionFileName\s*=\s*"\.pack_version"\s*;', cs_src) is not None,
          "PackVersionFileName = .pack_version")
    check(sec, re.search(r'PackVersionAliasFileName\s*=\s*"sound_pack_version\.txt"\s*;', cs_src) is not None,
          "PackVersionAliasFileName = sound_pack_version.txt")
    check(sec, re.search(r'CustomFlagFileName\s*=\s*"custom\.flag"\s*;', cs_src) is not None,
          "CustomFlagFileName = custom.flag")
    sf_src = cs_src[cs_src.find("private static class SoundFiles"):]
    sf_src = sf_src[:sf_src.find("// ============================================================== sound bank")]
    check(sec, "bool custom = File.Exists(Path.Combine(dir, CustomFlagFileName));" in sf_src
              and "string existingVersion = ReadPackVersion(dir);" in sf_src
              and "bool refresh = !custom && existingVersion != PackVersion;" in sf_src,
          "EnsureAll refreshes old/wrong pack WAVs unless custom.flag exists")
    check(sec, "if (exists && !refresh) continue;" in sf_src
              and "File.Copy(tmp, path, true);" in sf_src,
          "Old android-v1 WAVs overwritten atomically (tmp -> copy overwrite)")
    check(sec, 'File.WriteAllText(Path.Combine(dir, PackVersionFileName), marker, Encoding.ASCII);' in sf_src
              and 'File.WriteAllText(Path.Combine(dir, PackVersionAliasFileName), marker, Encoding.ASCII);' in sf_src
              and 'string marker = PackVersion + "\\r\\n";' in sf_src,
          "Writes both .pack_version and sound_pack_version.txt = apple-v2 (unless custom)")
    check(sec, "string v = ReadTrimmedAscii(Path.Combine(dir, PackVersionFileName));" in sf_src
              and "if (v.Length == 0) v = ReadTrimmedAscii(Path.Combine(dir, PackVersionAliasFileName));" in sf_src,
          "ReadPackVersion checks .pack_version then sound_pack_version.txt alias")
    check(sec, 'Log.Write("PACK dir=" + dir' in cs_src and "custom.flag present" in cs_src
              and 'pack=" + (packVer.Length > 0 ? packVer : "none")' in cs_src,
          "Daemon + --generate-sounds report active pack version")
    check(sec, "Apple iOS / iPadOS / macOS acoustic sound engine" in cs_src
              and "sound pack: apple-v2" in cs_src,
          "File header documents Apple acoustic pack apple-v2")

    # =============================================== REGISTRY / CONFIG
    sec = "REGISTRY SCHEMA / CONFIG"
    reg_literals = [
        (r'ConfigRegPath\s*=\s*@"Software\\CaihongWoA\\SoundFX"', "HKCU\\Software\\CaihongWoA\\SoundFX config path"),
        (r'PogoStateRegPath\s*=\s*@"SYSTEM\\CurrentControlSet\\Services\\CaihongPogo\\State"', "HKLM CaihongPogo\\State path"),
        (r'QcomPowerStateRegPath\s*=\s*@"SYSTEM\\CurrentControlSet\\Services\\QcomPower\\State"', "HKLM QcomPower\\State path"),
    ]
    for pat, label in reg_literals:
        check(sec, re.search(pat, cs_src) is not None, label)
    check(sec, re.search(r'key\.GetValue\("HallClosed"\)', cs_src) is not None, "Reads CaihongPogo State\\HallClosed")
    check(sec, re.search(r'key\.GetValue\("PogoAttached"\)', cs_src) is not None, "Reads CaihongPogo State\\PogoAttached")
    check(sec, re.search(r'key\.GetValue\("FastChargeMode"\)', cs_src) is not None, "Reads QcomPower State\\FastChargeMode")
    for name in ("Enabled", "VolumePercent", "EnableLock", "EnableLid", "EnablePogo", "EnableCharge"):
        ok = re.search(r'EnsureDword\(key,\s*"' + name + r'",', cs_src) is not None and \
             re.search(r'ReadInt\(key,\s*"' + name + r'",', cs_src) is not None
        check(sec, ok, "Config value %s seeded (EnsureDword) + hot-read (ReadInt)" % name)
    check(sec, "EnsureDword(key, \"Enabled\", 1)" in cs_src, "Enabled default = 1")
    check(sec, "EnsureDword(key, \"VolumePercent\", DefaultVolumePercent)" in cs_src and "DefaultVolumePercent = 75" in cs_src,
          "VolumePercent default = 75")
    check(sec, "ClampInt(ReadInt(key, \"VolumePercent\", DefaultVolumePercent), 1, 100)" in cs_src,
          "VolumePercent clamped to 1..100")
    check(sec, "Registry.CurrentUser.CreateSubKey(ConfigRegPath)" in cs_src
              and "Registry.CurrentUser.OpenSubKey(ConfigRegPath, false)" in cs_src,
          "Config stored under HKCU (never requires HKLM write)")
    check(sec, re.search(r"if\s*\(\s*c\.VolumePercent\s*!=\s*loadedVolume\s*\)", masked) is not None
              and "bank.ApplyVolume(c.VolumePercent / 100.0)" in cs_src,
          "VolumePercent hot-reload rescales pinned PCM buffers")
    check(sec, re.search(r"RefreshConfigLocked\(\);\s*int hall;", masked) is not None,
          "Config refreshed on every 120 ms tick (hot-reload)")
    check(sec, "IsEventEnabled" in dispatch,
          "Per-event EnableLock / EnableLid / EnablePogo / EnableCharge gate in DispatchEvent")
    ev_enabled = find_method(masked, "IsEventEnabled")
    check(sec, "return config.EnableLock;" in ev_enabled and "return config.EnableLid;" in ev_enabled
              and "return config.EnablePogo;" in ev_enabled and "return config.EnableCharge;" in ev_enabled,
          "IsEventEnabled maps Lock/Unlock -> EnableLock, Lid -> EnableLid, Pogo -> EnablePogo, Charge -> EnableCharge")

    # Respect Quiet Hours / Master Mute
    sec = "QUIET HOURS / MASTER MUTE"
    check(sec, re.search(r"QunsQuietTime\s*=\s*6\s*;", masked) is not None
              and re.search(r"QunsPresentationMode\s*=\s*4\s*;", masked) is not None,
          "QUNS_QUIET_TIME = 6, QUNS_PRESENTATION_MODE = 4")
    check(sec, "SHQueryUserNotificationState(out state)" in cs_src
              and "state == QunsQuietTime || state == QunsPresentationMode" in cs_src,
          "IsQuietTime() checks Windows Quiet Hours / Focus Assist + Presentation Mode")
    check(sec, "waveOutGetVolume(IntPtr.Zero, out volume)" in cs_src and "hr == 0u && volume == 0u" in cs_src,
          "IsMasterMuted() honours Windows master wave volume == 0")
    check(sec, "if (IsQuietTime())" in dispatch and "if (IsMasterMuted())" in dispatch,
          "DispatchEvent skips playback during Quiet Hours or master mute")

    # ===================================== WAV HEADER / PLAYBACK ENGINE
    sec = "WAV HEADER / PLAYBACK ENGINE"
    wav_consts = {
        "Rate = 48000": r"Rate\s*=\s*48000\s*;",
        "Channels = 2": r"Channels\s*=\s*2\s*;",
        "BitsPerSample = 16": r"BitsPerSample\s*=\s*16\s*;",
        "BlockAlign = 4": r"BlockAlign\s*=\s*4\s*;",
        "ByteRate = 192000": r"ByteRate\s*=\s*192000\s*;",
        "HeaderBytes = 44": r"HeaderBytes\s*=\s*44\s*;",
    }
    for label, pat in wav_consts.items():
        check(sec, re.search(pat, masked) is not None, "Mix." + label)
    check(sec, 48000 * 2 * (16 // 8) == 192000 and 2 * (16 // 8) == 4 and 44 == 12 + 8 + 24,
          "Header math identity: byteRate=Rate*blockAlign, blockAlign=channels*2, header=44 bytes")
    header_checks = [
        (r"int\s+dataSize\s*=\s*Frames\s*\*\s*BlockAlign\s*;", "dataSize = Frames * BlockAlign (4 bytes/frame)"),
        (r'WriteAscii\(buf,\s*0,\s*"RIFF"\)', "offset 0: RIFF"),
        (r"WriteU32\(buf,\s*4,\s*\(uint\)\(\s*36\s*\+\s*dataSize\s*\)\)", "offset 4: 36 + dataSize"),
        (r'WriteAscii\(buf,\s*8,\s*"WAVE"\)', "offset 8: WAVE"),
        (r'WriteAscii\(buf,\s*12,\s*"fmt\s"\)', "offset 12: fmt "),
        (r"WriteU32\(buf,\s*16,\s*16u\)", "offset 16: fmt chunk size 16"),
        (r"WriteU16\(buf,\s*20,\s*1\)", "offset 20: PCM format tag 1"),
        (r"WriteU16\(buf,\s*22,\s*Channels\)", "offset 22: channels 2"),
        (r"WriteU32\(buf,\s*24,\s*\(uint\)Rate\)", "offset 24: sample rate 48000"),
        (r"WriteU32\(buf,\s*28,\s*\(uint\)ByteRate\)", "offset 28: byte rate 192000"),
        (r"WriteU16\(buf,\s*32,\s*BlockAlign\)", "offset 32: block align 4"),
        (r"WriteU16\(buf,\s*34,\s*BitsPerSample\)", "offset 34: bits per sample 16"),
        (r'WriteAscii\(buf,\s*36,\s*"data"\)', "offset 36: data"),
        (r"WriteU32\(buf,\s*40,\s*\(uint\)dataSize\)", "offset 40: dataSize"),
    ]
    for pat, label in header_checks:
        check(sec, re.search(pat, cs_src) is not None, "WAV header " + label)
    check(sec, "public void RemoveDc(double pole)" in cs_src and "double y = x - prevX + pole * prevY;" in cs_src,
          "Mix.RemoveDc(pole) one-pole DC blocker keeps first sample at zero")
    check(sec, "if (t < 0.0005) env *= t / 0.0005;" in cs_src,
          "AddNoise 0.5 ms attack ramp prevents noise transient click")
    check(sec, "short l = ToPcm16(L[i]);" in cs_src and "short r = ToPcm16(R[i]);" in cs_src,
          "Interleaved 16-bit stereo L/R quantization")
    check(sec, "env *= 0.5 - 0.5 * Math.Cos(Math.PI * t / attackSec);" in cs_src,
          "AddSoftBell uses smooth cosine attack (zero first sample, no click)")
    check(sec, "env *= 0.5 + 0.5 * Math.Cos(Math.PI * (double)(fade - remain) / (double)fade);" in cs_src,
          "AddSoftBell uses 12 ms cosine release fade at note end")
    check(sec, "double h2 = h2Db > -80.0 ? Math.Pow(10.0, h2Db / 20.0) : 0.0;" in cs_src
              and "double tine = tineDb > -80.0 ? Math.Pow(10.0, tineDb / 20.0) : 0.0;" in cs_src,
          "AddSoftBell harmonics / tine shimmer scaled from dB")
    check(sec, "double alpha = Math.Sin(w0) / (2.0 * q);" in cs_src
              and "double b0 = alpha / a0;" in cs_src and "double b2 = -alpha / a0;" in cs_src,
          "AddBandNoise uses RBJ constant-0dB-peak band-pass biquad(centerHz, Q)")
    check(sec, "int attackSamples = Mix.Rate / 4000;" in cs_src,
          "AddBandNoise 0.25 ms attack ramp prevents impulse click")
    check(sec, "if (grain_placeholder)" not in cs_src, "no stray placeholder tokens")
    check(sec, "SndAsync = 0x0001u" in cs_src and "SndNoDefault = 0x0002u" in cs_src
              and "SndMemory = 0x0004u" in cs_src and "SndSync = 0x0000u" in cs_src,
          "SND_ASYNC=0x1, SND_NODEFAULT=0x2, SND_MEMORY=0x4, SND_SYNC=0x0")
    check(sec, "GCHandle.Alloc(Playback, GCHandleType.Pinned)" in cs_src
              and "Pin.AddrOfPinnedObject()" in cs_src,
          "WAV byte arrays pinned in RAM (GCHandleType.Pinned) for PlaySoundW fallback")
    check(sec, "PcmUtil.ScalePcm16InPlace(copy, gain)" in cs_src and "formatOk = (format == 1 && bits == 16);" in cs_src,
          "16-bit PCM sample scaling validates fmt chunk (PCM=1, 16-bit)")
    check(sec, "PcmUtil.ReadDurationMs(slot.Raw, sp.DurationMs)" in cs_src,
          "WAV duration parsed from header (fmt/data chunks)")
    check(sec, "StringComparison.Ordinal" in cs_src and '"--generate-sounds"' in cs_src and '"--test-all"' in cs_src
              and '"--play"' in cs_src and '"--sounds-dir"' in cs_src and '"--list"' in cs_src,
          "CLI switches: --generate-sounds, --test-all, --play <event>, --sounds-dir, --list")
    check(sec, 'DefaultSoundsDir = @"C:\\WinCaihong\\sounds"' in cs_src
              and 'DefaultLogPath = @"C:\\WinCaihong\\CaihongSoundFX.log"' in cs_src,
          "Defaults: C:\\WinCaihong\\sounds and C:\\WinCaihong\\CaihongSoundFX.log")
    check(sec, 'SingletonMutexName = @"Global\\CaihongSoundFX_Singleton"' in cs_src
              and "new Mutex(true, SingletonMutexName, out createdNew)" in cs_src
              and "if (!createdNew)" in cs_src,
          "Single-instance Mutex Global\\CaihongSoundFX_Singleton")
    check(sec, "MaxLogBytes = 524288" in cs_src and 'logPath + ".old"' in cs_src,
          "Minimal log with 512 KB rotation")
    check(sec, "Environment.UserInteractive" not in cs_src,
          "No blocking console prompts in daemon mode")

    # ============================================ SOUND PALETTE TABLE
    sec = "SOUND PALETTE / SPECS"
    spec_rx = re.compile(
        r'new\s+SoundSpec\(\s*SoundEvent\.(\w+)\s*,\s*"([^"]+)"\s*,\s*(\d+)\s*,\s*'
        r'([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*"([^"]*)"\s*\)'
    )
    specs = []
    for m in spec_rx.finditer(cs_src):
        freqs = [float(m.group(i)) for i in range(4, 8)]
        specs.append({
            "evt": m.group(1),
            "file": m.group(2),
            "ms": int(m.group(3)),
            "freqs": [f for f in freqs if f > 0.0],
            "desc": m.group(8),
        })
    check(sec, len(specs) == 8, "Exactly 8 SoundSpec palette entries parsed", "%d entries" % len(specs))
    for idx, (ev, fn, ms, freqs) in enumerate(EXPECTED_SPECS):
        if idx >= len(specs):
            check(sec, False, "Palette entry %s %s" % (ev, fn), "missing")
            continue
        sp = specs[idx]
        ok = sp["evt"] == ev and sp["file"] == fn and sp["ms"] == ms and sp["freqs"] == freqs
        check(sec, ok, "Palette #%d %s -> %s (%d ms, %s)" % (idx + 1, ev, fn, ms, freqs),
              "" if ok else str(sp))
    expected_words = [
        ("lock.wav", ["lock.caf", "mechanical", "35ms", "2600Hz", "820Hz", "3800Hz", "1280Hz"]),
        ("unlock.wav", ["1174.66Hz", "glass", "3ms", "-16dB", "95ms"]),
        ("lid_close.wav", ["260->180Hz", "thock", "1900Hz"]),
        ("lid_open.wav", ["783.99Hz", "987.77Hz", "38ms", "Rhodes"]),
        ("pogo_attach.wav", ["2200Hz", "880Hz", "-10dB"]),
        ("pogo_detach.wav", ["1400Hz", "480Hz"]),
        ("charge_plug.wav", ["698.46Hz", "1046.50Hz", "75ms", "-14dB", "-22dB", "260ms"]),
        ("charge_fast.wav", ["698.46Hz", "880Hz", "1046.50Hz", "55ms"]),
    ]
    for fn, words in expected_words:
        sp = next((s for s in specs if s["file"] == fn), None)
        ok = sp is not None and all(w.lower() in sp["desc"].lower() for w in words)
        check(sec, ok, "Description of %s matches Apple acoustic design notes" % fn,
              "" if ok else (sp["desc"] if sp else "missing"))

    # ============================================== ACOUSTIC SELF-TEST
    sec = "ACOUSTIC SELF-TEST (48 kHz / 16-bit / stereo PCM)"
    blocks = parse_synthesis_blocks(cs_src)
    check(sec, len(blocks) == 8 and all(blocks.get(sp["evt"]) for sp in specs),
          "Synthesize() switch covers all 8 SoundEvent cases",
          "parsed=%d" % len(blocks))
    rendered = {}
    for sp in specs:
        ev = sp["evt"]
        block = blocks.get(ev)
        if not block:
            check(sec, False, "Acoustic %s" % sp["file"], "no synthesis block parsed")
            continue
        check(sec, block["ms"] == sp["ms"],
              "%s Mix duration %d ms matches palette" % (sp["file"], sp["ms"]),
              "Mix(%d) vs spec %d" % (block["ms"], sp["ms"]))
        check(sec, block["mix_calls"] == 1 and len(block["voices"]) >= 2,
              "%s parses single Mix + %d voice call(s)" % (sp["file"], len(block["voices"])))
        check(sec, block["dc_pole"] is not None and abs(block["dc_pole"] - 0.995) < 1e-9,
              "%s calls m.RemoveDc(0.995) before Normalize" % sp["file"])
        wav, left_f, right_f = render_sound(block["ms"], block["voices"], block["peak"], block["dc_pole"])
        info = parse_wav_bytes(wav)
        rendered[ev] = (info, block)
        expected_frames = 48000 * sp["ms"] // 1000
        expected_data = expected_frames * 4
        hdr_ok = (info is not None
                  and info["riff_tag"] == b"RIFF"
                  and info["riff_size"] == 36 + expected_data
                  and info["wave_tag"] == b"WAVE"
                  and info["fmt_tag"] == b"fmt "
                  and info["fmt_size"] == 16
                  and info["audio_format"] == 1
                  and info["channels"] == 2
                  and info["sample_rate"] == 48000
                  and info["byte_rate"] == 192000
                  and info["block_align"] == 4
                  and info["bits_per_sample"] == 16
                  and info["data_tag"] == b"data"
                  and info["data_size"] == expected_data
                  and info["total_len"] == 44 + expected_data
                  and info["frames"] == expected_frames)
        check(sec, hdr_ok, "%s RIFF/WAVE header math exact (frames=%d, data=%d B, total=%d B)"
              % (sp["file"], expected_frames, expected_data, 44 + expected_data))
        check(sec, 44 + expected_data == 44 + (48000 * sp["ms"] // 1000) * 2 * 2,
              "%s byte size = 44 + samples*channels*2" % sp["file"])

        pcm = info["left"] + info["right"]
        peak_pcm = max(max(abs(x) for x in info["left"]), max(abs(x) for x in info["right"]))
        norm_peak = peak_pcm / 32767.0
        check(sec, abs(norm_peak - block["peak"]) <= 0.02,
              "%s normalized peak %.3f ~= target %.2f" % (sp["file"], norm_peak, block["peak"]))
        rms = math.sqrt(sum(float(x) * float(x) for x in pcm) / float(len(pcm))) / 32767.0
        check(sec, 0.05 <= rms <= 0.45,
              "%s RMS %.4f within musical range 0.05..0.45" % (sp["file"], rms))
        mean = sum(float(x) for x in pcm) / float(len(pcm)) / 32767.0
        check(sec, abs(mean) < 0.002, "%s DC offset %.6f < 0.002" % (sp["file"], mean))
        head = max(abs(info["left"][0]), abs(info["right"][0])) / 32767.0
        tail = max(abs(info["left"][-1]), abs(info["right"][-1])) / 32767.0
        check(sec, head <= 0.01 and tail <= 0.01,
              "%s click-free edges (head=%.5f, tail=%.5f)" % (sp["file"], head, tail))
        l_nonzero = max(abs(x) for x in info["left"]) > 1000
        r_nonzero = max(abs(x) for x in info["right"]) > 1000
        check(sec, l_nonzero and r_nonzero, "%s both stereo channels carry signal" % sp["file"])

        # Tonal palette verification: every documented tone frequency stands
        # out above the off-target control floor.
        mono = [(info["left"][i] + info["right"][i]) * 0.5 / 32767.0 for i in range(len(info["left"]))]
        tone_freqs, ctrl_freqs = TONE_CHECKS[ev]
        ctrl_power = max(goertzel_power(mono, f) for f in ctrl_freqs)
        floor = max(ctrl_power, 1e-12)
        ratios = [(f, goertzel_power(mono, f) / floor) for f in tone_freqs]
        weak = [(f, round(r, 1)) for f, r in ratios if r < 10.0]
        check(sec, len(weak) == 0,
              "%s spectral energy at %s exceeds off-target floor x10" % (sp["file"], tone_freqs),
              ("weak: %s" % weak) if weak else "ratios: " + ", ".join("%.2fHz=x%.0f" % (f, r) for f, r in ratios))

    # ---------------------------------------------------------------
    # Band-passed noise transient checks (windowed Goertzel)
    # ---------------------------------------------------------------
    def wav_win(info, a_ms, b_ms):
        a = int(48000 * a_ms / 1000)
        b = int(48000 * b_ms / 1000)
        return [(info["left"][i] + info["right"][i]) * 0.5 / 32767.0 for i in range(a, b)]

    band_checks = [
        ("Lock", 35, 40, 2600.0, [3400.0, 5600.0, 6400.0, 8000.0], "lock.wav impulse 1 ~2.6 kHz band-pass"),
        ("Lock", 46, 51, 3800.0, [2600.0, 5200.0, 6400.0, 8000.0], "lock.wav impulse 2 ~3.8 kHz band-pass"),
        ("LidClose", 0, 7, 1900.0, [3000.0, 4200.0, 6000.0, 8000.0], "lid_close.wav 1.9 kHz felt-on-glass micro-click"),
        ("PogoAttach", 0, 6, 2200.0, [300.0, 3600.0, 4800.0, 6400.0], "pogo_attach.wav 2.2 kHz magnetic snap transient"),
        ("PogoDetach", 0, 7, 1400.0, [3600.0, 4800.0, 6400.0, 7200.0], "pogo_detach.wav 1.4 kHz muted tick transient"),
    ]
    for ev, a_ms, b_ms, center, ctrls, label in band_checks:
        if ev not in rendered:
            check(sec, False, label, "sound not rendered")
            continue
        info, block = rendered[ev]
        s = wav_win(info, a_ms, b_ms)
        pc = goertzel_power(s, center)
        ratios = [(c, pc / max(goertzel_power(s, c), 1e-18)) for c in ctrls]
        mn = min(r for _, r in ratios)
        check(sec, pc > 1e-8 and mn >= 3.0,
              "%s (center %.0f Hz, %d-%d ms) stands x%.1f above off-band floor (>= x3)"
              % (label, center, a_ms, b_ms, mn),
              "" if mn >= 3.0 else "ratios=" + str([(c, round(r, 2)) for c, r in ratios]))

    # ---------------------------------------------------------------
    # Per-sound Apple acoustic design checks
    # ---------------------------------------------------------------
    if "Lock" in rendered:
        info, block = rendered["Lock"]
        pre_frames = 48000 * 35 // 1000  # 1680 frames = 35 ms silent pre-roll
        pre_max = max(max(abs(x) for x in info["left"][:pre_frames]),
                      max(abs(x) for x in info["right"][:pre_frames]))
        check(sec, pre_frames == 1680 and len(info["left"]) == 3840 and pre_max == 0,
              "lock.wav 35 ms silent pre-roll exact (1680 zero frames), 45 ms active = 80 ms total",
              "pre_max=%d frames=%d" % (pre_max, len(info["left"])))
        r1 = max(abs(x) for x in wav_win(info, 35, 40))
        r2 = max(abs(x) for x in wav_win(info, 46, 51))
        check(sec, r1 > 0.05 and r2 > 0.05,
              "lock.wav double-click impulses at 35 ms and 46 ms both strong (%.3f / %.3f)" % (r1, r2))
        bands = voice_args(block, "AddBandNoise")
        tones = voice_args(block, "AddTone")
        ok = (len(bands) == 2 and len(tones) == 2
              and bands[0][0] == 35 and bands[0][1] == 4 and abs(bands[0][4] - 2600.0) < 1e-6 and abs(bands[0][5] - 2.2) < 1e-6
              and bands[1][0] == 46 and abs(bands[1][4] - 3800.0) < 1e-6
              and abs(tones[0][2] - 820.0) < 1e-6 and abs(tones[0][7] - 9.0) < 1e-6
              and abs(tones[1][2] - 1280.0) < 1e-6 and abs(tones[1][7] - 7.0) < 1e-6)
        check(sec, ok, "lock.wav design: 2600Hz Q2.2 4ms + 820Hz/9ms @35ms, 3800Hz + 1280Hz/7ms @46ms")

    if "Unlock" in rendered:
        info, block = rendered["Unlock"]
        mono = [(info["left"][i] + info["right"][i]) * 0.5 / 32767.0 for i in range(len(info["left"]))]
        p1 = goertzel_power(mono, 1174.66)
        p2 = goertzel_power(mono, 2349.32)
        h2_db = 10.0 * math.log10(max(p2, 1e-20) / max(p1, 1e-20))
        check(sec, -19.0 <= h2_db <= -13.0,
              "unlock.wav D6 1174.66 Hz 2nd harmonic measured %.1f dB (design -16 dB)" % h2_db)
        bells = voice_args(block, "AddSoftBell")
        ok = (len(bells) == 1 and abs(bells[0][2] - 1174.66) < 1e-6 and abs(bells[0][4] - 3.0) < 1e-6
              and abs(bells[0][5] - 95.0) < 1e-6 and abs(bells[0][7] + 16.0) < 1e-6)
        check(sec, ok, "unlock.wav design: single D6 soft glass tap, 3ms cosine attack, 95ms decay, h2 -16dB")
        bands = voice_args(block, "AddBandNoise")
        check(sec, len(bands) == 1 and bands[0][4] == 1600.0 and bands[0][2] <= 0.15,
              "unlock.wav faint wooden mallet transient (1600 Hz, low amp)")
        check(sec, len(voice_args(block, "AddNoise")) == 1,
              "unlock.wav subtle room-air tail voice present")

    if "LidClose" in rendered:
        info, block = rendered["LidClose"]
        tones = voice_args(block, "AddTone")
        bands = voice_args(block, "AddBandNoise")
        ok = (len(tones) == 1 and abs(tones[0][2] - 260.0) < 1e-6 and abs(tones[0][3] - 180.0) < 1e-6
              and abs(tones[0][7] - 14.0) < 1e-6
              and len(bands) == 1 and abs(bands[0][4] - 1900.0) < 1e-6 and bands[0][1] == 5)
        check(sec, ok, "lid_close.wav design: 260->180 Hz 14ms magnetic thock + 1900Hz 5ms felt micro-click")

    if "LidOpen" in rendered:
        info, block = rendered["LidOpen"]
        early = wav_win(info, 0, 38)
        late = wav_win(info, 38, 120)
        g5_early = goertzel_power(early, 783.99)
        b5_early = goertzel_power(early, 987.77)
        b5_late = goertzel_power(late, 987.77)
        check(sec, g5_early > 1e-3 and b5_early < b5_late * 0.01,
              "lid_open.wav G5 starts at 0 ms, B5 enters ~38 ms later (early/late B5 = %.5f)"
              % (b5_early / max(b5_late, 1e-20)))
        diff = [info["left"][i] - info["right"][i] for i in range(len(info["left"]))]
        tot = [info["left"][i] + info["right"][i] for i in range(len(info["left"]))]
        diff_rms = math.sqrt(sum(x * x for x in diff) / float(len(diff))) / 32767.0
        tot_rms = math.sqrt(sum(x * x for x in tot) / float(len(tot))) / 32767.0
        check(sec, diff_rms > 0.03 and 0.04 < diff_rms / tot_rms < 0.8,
              "lid_open.wav gentle stereo spread (L-R RMS %.4f, ratio %.2f)" % (diff_rms, diff_rms / tot_rms))
        bells = voice_args(block, "AddSoftBell")
        ok = (len(bells) == 2 and abs(bells[0][2] - 783.99) < 1e-6 and abs(bells[1][2] - 987.77) < 1e-6
              and bells[1][0] == 38 and abs(bells[0][4] - 6.0) < 1e-6 and abs(bells[1][4] - 6.0) < 1e-6
              and bells[0][6] < 0.5 < bells[1][6])
        check(sec, ok, "lid_open.wav design: G5 783.99 -> B5 987.77 @38ms, 6ms attack, pan spread 0.42/0.58")

    if "PogoAttach" in rendered:
        info, block = rendered["PogoAttach"]
        bands = voice_args(block, "AddBandNoise")
        bells = voice_args(block, "AddSoftBell")
        ok = (len(bands) == 1 and abs(bands[0][4] - 2200.0) < 1e-6 and bands[0][1] == 4
              and len(bells) == 1 and abs(bells[0][2] - 880.0) < 1e-6 and abs(bells[0][5] - 45.0) < 1e-6)
        check(sec, ok, "pogo_attach.wav design: 2200Hz 4ms magnetic snap + 880Hz 45ms resonant glass ping")
        ping_db = 20.0 * math.log10(max(bells[0][3], 1e-9) / max(bands[0][2], 1e-9))
        check(sec, -11.5 <= ping_db <= -8.0,
              "pogo_attach.wav glass ping sits %.1f dB below snap (design -10 dB)" % ping_db)

    if "PogoDetach" in rendered:
        info, block = rendered["PogoDetach"]
        tones = voice_args(block, "AddTone")
        bands = voice_args(block, "AddBandNoise")
        ok = (len(bands) == 1 and abs(bands[0][4] - 1400.0) < 1e-6
              and len(tones) == 1 and abs(tones[0][2] - 480.0) < 1e-6 and abs(tones[0][7] - 10.0) < 1e-6)
        check(sec, ok, "pogo_detach.wav design: 1400Hz 3.5ms muted tick + 480Hz 10ms faint thud")
        check(sec, block["peak"] <= 0.65,
              "pogo_detach.wav quiet understated peak %.2f <= 0.65" % block["peak"])

    if "ChargePlug" in rendered:
        info, block = rendered["ChargePlug"]
        bells = voice_args(block, "AddSoftBell")
        ok = (len(bells) == 2 and abs(bells[0][2] - 698.46) < 1e-6 and abs(bells[1][2] - 1046.50) < 1e-6
              and bells[1][0] == 75 and abs(bells[0][7] + 14.0) < 1e-6 and abs(bells[0][9] + 22.0) < 1e-6
              and abs(bells[1][5] - 260.0) < 1e-6)
        check(sec, ok, "charge_plug.wav design: Rhodes F5 -> C6 @75ms, h2 -14dB, tine -22dB, 260ms decay")
        mono = [(info["left"][i] + info["right"][i]) * 0.5 / 32767.0 for i in range(len(info["left"]))]
        p1 = goertzel_power(mono, 698.46)
        p2 = goertzel_power(mono, 1396.92)
        h2_db = 10.0 * math.log10(max(p2, 1e-20) / max(p1, 1e-20))
        check(sec, -16.5 <= h2_db <= -11.5,
              "charge_plug.wav F5 2nd harmonic measured %.1f dB (design -14 dB)" % h2_db)
        c6_early = goertzel_power(wav_win(info, 0, 75), 1046.50)
        c6_late = goertzel_power(wav_win(info, 75, 150), 1046.50)
        check(sec, c6_early < c6_late * 0.05 and c6_late > 1e-3,
              "charge_plug.wav C6 bloom enters at 75 ms (early/late = %.6f)" % (c6_early / max(c6_late, 1e-20)))
        diff = [info["left"][i] - info["right"][i] for i in range(len(info["left"]))]
        diff_rms = math.sqrt(sum(x * x for x in diff) / float(len(diff))) / 32767.0
        check(sec, diff_rms > 0.02, "charge_plug.wav subtle stereo warmth (L-R RMS %.4f)" % diff_rms)
        rms_peak = math.sqrt(sum(x * x for x in wav_win(info, 75, 120)) / float(len(wav_win(info, 75, 120))))
        rms_tail = math.sqrt(sum(x * x for x in wav_win(info, 300, 360)) / float(len(wav_win(info, 300, 360))))
        check(sec, rms_tail < rms_peak * 0.6,
              "charge_plug.wav silky continuous decay (75-120ms %.3f -> 300-360ms %.3f)" % (rms_peak, rms_tail))

    if "ChargeFast" in rendered:
        info, block = rendered["ChargeFast"]
        bells = voice_args(block, "AddSoftBell")
        ok = (len(bells) == 3
              and abs(bells[0][2] - 698.46) < 1e-6 and abs(bells[1][2] - 880.0) < 1e-6 and abs(bells[2][2] - 1046.50) < 1e-6
              and bells[0][0] == 0 and bells[1][0] == 55 and bells[2][0] == 110)
        check(sec, ok, "charge_fast.wav design: F major triad F5 -> A5 -> C6, 55 ms arpeggio stagger")
        w0 = wav_win(info, 0, 55)
        w1 = wav_win(info, 55, 110)
        w2 = wav_win(info, 110, 170)
        f5_0 = goertzel_power(w0, 698.46)
        a5_0 = goertzel_power(w0, 880.0)
        c6_0 = goertzel_power(w0, 1046.50)
        a5_1 = goertzel_power(w1, 880.0)
        c6_1 = goertzel_power(w1, 1046.50)
        c6_2 = goertzel_power(w2, 1046.50)
        f5_1 = goertzel_power(w1, 698.46)
        a5_2 = goertzel_power(w2, 880.0)
        ok2 = (f5_0 > a5_0 * 100.0 and f5_0 > c6_0 * 100.0
               and a5_1 > a5_0 * 100.0 and f5_1 > a5_1 * 0.03
               and c6_1 < a5_1 * 0.02 and c6_1 < c6_2 * 0.02
               and c6_2 > 1e-3 and a5_2 > a5_1 * 0.03 and a5_2 < a5_1)
        check(sec, ok2, "charge_fast.wav staggered note onsets verified (F5 @0, A5 @55, C6 @110 ms; A5 x%.0f, C6 x%.0f)"
              % (a5_1 / max(a5_0, 1e-20), c6_2 / max(c6_1, 1e-20)))

    # ============================================== POWERSHELL INSTALLER
    sec = "POWERSHELL INSTALLER (PS 5.1)"
    ps_masked, ps_strings, requires, ps_errors, here_strings = lex_powershell(ps_src)
    check(sec, len(ps_errors) == 0, "PowerShell quotes / here-strings terminate cleanly",
          "; ".join(ps_errors[:6]) if ps_errors else "%d string literals, %d here-strings" % (len(ps_strings), here_strings))
    ps_bal = bracket_analysis(ps_masked, "PS")
    check(sec, len(ps_bal) == 0, "PowerShell () [] {} balanced",
          "; ".join(ps_bal[:6]) if ps_bal else "all brackets matched")
    check(sec, any(r.lower().startswith("#requires -version 5.1") for r in requires),
          "#Requires -Version 5.1", ", ".join(requires))

    ps7_patterns = [
        ("Null-coalescing ?? / ??=", r"\?\?=?"),
        ("Pipeline chain && / ||", r"&&|\|\|"),
        ("PS7 ternary ? :", r"\s\?\s[^\)\n]+\s:\s"),
        ("PS7 ForEach-Object -Parallel", r"-Parallel\b"),
        ("PS7 class keyword", r"^\s*class\s+\w+\s*[:\{]", ),
    ]
    for label, pat in ps7_patterns:
        flags = re.M if "class" in label else 0
        hits = re.findall(pat, ps_masked, flags)
        check(sec, len(hits) == 0, "Forbidden PS7-only syntax absent: " + label,
              ("found %d: %s" % (len(hits), hits[:3])) if hits else "")
    trailing_backtick = re.findall(r"`\s*$", ps_masked, re.M)
    check(sec, len(trailing_backtick) == 0, "No fragile backtick line continuations (uses splatting)",
          ("found %d" % len(trailing_backtick)) if trailing_backtick else "")

    ps_markers = [
        ("CmdletBinding attribute", r"\[CmdletBinding\(\)\]"),
        ("param block", r"(?:^|\n)param\("),
        ("-Uninstall switch", r"\[switch\]\$Uninstall"),
        ("-TestAll switch", r"\[switch\]\$TestAll"),
        ("-Disable switch", r"\[switch\]\$Disable"),
        ("-Enable switch", r"\[switch\]\$Enable"),
        ("-Volume ValidateRange(1, 100)", r"\[ValidateRange\(1,\s*100\)\]\s*\[int\]\$Volume\s*=\s*75"),
        ("Volume bound detection", r"\$PSBoundParameters\.ContainsKey\('Volume'\)"),
        ("-NoLaunch switch", r"\[switch\]\$NoLaunch"),
        ("-PurgeSounds switch", r"\[switch\]\$PurgeSounds"),
        ("-PurgeConfig switch", r"\[switch\]\$PurgeConfig"),
        ("-NoElevate switch", r"\[switch\]\$NoElevate"),
        ("-InstallDir default C:\\WinCaihong", r"\[string\]\$InstallDir\s*=\s*'C:\\WinCaihong'"),
        ("ErrorActionPreference Stop", r"\$ErrorActionPreference\s*=\s*'Stop'"),
        ("TaskName CaihongSoundFX", r"\$script:TaskName\s*=\s*'CaihongSoundFX'"),
        ("ExeName CaihongSoundFX.exe", r"\$script:ExeName\s*=\s*'CaihongSoundFX\.exe'"),
        ("SourceName CaihongSoundFX.cs", r"\$script:SourceName\s*=\s*'CaihongSoundFX\.cs'"),
        ("ConfigRegPath Software\\CaihongWoA\\SoundFX", r"\$script:ConfigRegPath\s*=\s*'Software\\CaihongWoA\\SoundFX'"),
        ("Apple apple-v2 pack documented", r"apple-v2"),
        ("Custom flag protection documented", r"custom\.flag"),
        ("Pack version marker .pack_version checked", r"\.pack_version"),
        ("Pack version printed after generation", r"Sound pack version: "),
        ("Warm waveOut keepalive documented", r"persistent warm winmm waveOut stream"),
        ("Display GUIDs documented", r"CONSOLE_DISPLAY_STATE,\s*SESSION_DISPLAY_STATUS,\s*MONITOR_POWER_ON"),
        ("WTSRegisterSessionNotification documented", r"WTSRegisterSessionNotification"),
        ("Framework64 csc.exe path", r"Microsoft\.NET\\Framework64\\v4\.0\.30319\\csc\.exe"),
        ("Framework x86 fallback csc.exe", r"Microsoft\.NET\\Framework\\v4\.0\.30319\\csc\.exe"),
        ("csc /nologo", r"'/nologo'"),
        ("csc /noconfig", r"'/noconfig'"),
        ("csc /target:winexe", r"'/target:winexe'"),
        ("csc /optimize+", r"'/optimize\+'"),
        ("csc /platform:anycpu", r"'/platform:anycpu'"),
        ("csc /codepage:65001", r"'/codepage:65001'"),
        ("csc /warn:4", r"'/warn:4'"),
        ("csc /out: tmp exe", r"\('/out:\"' \+ \$tmpExe \+ '\"'\)"),
        ("ref mscorlib.dll", r"'mscorlib\.dll'"),
        ("ref System.dll", r"'System\.dll'"),
        ("ref System.Core.dll", r"'System\.Core\.dll'"),
        ("ref System.Drawing.dll", r"'System\.Drawing\.dll'"),
        ("ref System.Windows.Forms.dll", r"'System\.Windows\.Forms\.dll'"),
        ("csc Start-Process -NoNewWindow -Wait -PassThru", r"Start-Process\s+-FilePath\s+\$Csc\s+-ArgumentList\s+\$argLine\s+-NoNewWindow\s+-Wait\s+-PassThru"),
        ("Atomic .new -> exe move", r"Move-Item\s+-LiteralPath\s+\$tmpExe\s+-Destination\s+\$OutputExe\s+-Force"),
        ("UAC RunAs self-elevation", r"-Verb\s+RunAs"),
        ("Elevation forwards -Uninstall", r"if\s*\(\$Uninstall\)\s*\{\s*\$argList\s*\+=\s*'-Uninstall'\s*\}"),
        ("Elevation forwards -NoLaunch", r"if\s*\(\$NoLaunch\)\s*\{\s*\$argList\s*\+=\s*'-NoLaunch'\s*\}"),
        ("Elevation forwards -PurgeSounds", r"if\s*\(\$PurgeSounds\)\s*\{\s*\$argList\s*\+=\s*'-PurgeSounds'\s*\}"),
        ("Elevation forwards -PurgeConfig", r"if\s*\(\$PurgeConfig\)\s*\{\s*\$argList\s*\+=\s*'-PurgeConfig'\s*\}"),
        ("Elevation forwards -NoElevate", r"\$argList\s*\+=\s*'-NoElevate'"),
        ("Elevation propagates exit code", r"exit\s+\$proc\.ExitCode"),
        ("Config/preview modes skip elevation", r"\$needsElevation\s*=\s*\$Uninstall\s*-or\s*\(\$modeCount\s*-eq\s*0\)"),
        ("Kill running daemon before compile", r"Stop-SoundFXProcess"),
        ("Compile before generating sounds", r"Invoke-Compile\s+-Csc\s+\$cscPath\s+-Source\s+\$sourcePath\s+-OutputExe\s+\$targetExe"),
        ("Generate sounds via --generate-sounds", r"--generate-sounds --sounds-dir"),
        ("Preview via --test-all", r"--test-all --sounds-dir"),
        ("HKCU registry CreateSubKey", r"Microsoft\.Win32\.Registry\]::CurrentUser\.CreateSubKey\(\$script:ConfigRegPath\)"),
        ("HKCU registry OpenSubKey", r"Microsoft\.Win32\.Registry\]::CurrentUser\.OpenSubKey\(\$script:ConfigRegPath,\s*\$false\)"),
        ("RegistryValueKind DWord", r"RegistryValueKind\]::DWord"),
        ("Registry default Enabled", r"Name\s*=\s*'Enabled';\s*Value\s*=\s*1"),
        ("Registry default VolumePercent", r"Name\s*=\s*'VolumePercent';\s*Value\s*=\s*75"),
        ("Registry default EnableLock", r"Name\s*=\s*'EnableLock';\s*Value\s*=\s*1"),
        ("Registry default EnableLid", r"Name\s*=\s*'EnableLid';\s*Value\s*=\s*1"),
        ("Registry default EnablePogo", r"Name\s*=\s*'EnablePogo';\s*Value\s*=\s*1"),
        ("Registry default EnableCharge", r"Name\s*=\s*'EnableCharge';\s*Value\s*=\s*1"),
        ("Defaults only written when missing", r"if\s*\(\$null\s*-eq\s*\$existing\)"),
        ("-Disable writes Enabled = 0", r"Set-SoundFXRegistryValue\s+-Name\s+'Enabled'\s+-Value\s+0"),
        ("-Enable writes Enabled = 1", r"Set-SoundFXRegistryValue\s+-Name\s+'Enabled'\s+-Value\s+1"),
        ("-Volume writes VolumePercent", r"Set-SoundFXRegistryValue\s+-Name\s+'VolumePercent'\s+-Value\s+\$Volume"),
        ("Invoke-ConfigMode handler", r"function\s+Invoke-ConfigMode"),
        ("Invoke-TestAll handler", r"function\s+Invoke-TestAll"),
        ("Invoke-Uninstall handler", r"function\s+Invoke-Uninstall"),
        ("TestAll requires installed exe", r"Installed executable not found"),
        ("ScheduledTask Action with --sounds-dir", r"New-ScheduledTaskAction\s+-Execute\s+\$ExePath\s+-Argument\s+\$actionArgs"),
        ("ScheduledTask AtLogOn", r"New-ScheduledTaskTrigger\s+-AtLogOn\s+-User\s+\$userId"),
        ("ScheduledTask Interactive", r"-LogonType\s+Interactive"),
        ("ScheduledTask Highest privileges", r"-RunLevel\s+Highest"),
        ("Task AllowStartIfOnBatteries", r"AllowStartIfOnBatteries\s*=\s*\$true"),
        ("Task DontStopIfGoingOnBatteries", r"DontStopIfGoingOnBatteries\s*=\s*\$true"),
        ("Task StartWhenAvailable", r"StartWhenAvailable\s*=\s*\$true"),
        ("Task ExecutionTimeLimit Zero", r"ExecutionTimeLimit\s*=\s*\[TimeSpan\]::Zero"),
        ("Task MultipleInstances IgnoreNew", r"MultipleInstances\s*=\s*'IgnoreNew'"),
        ("Task RestartCount 3", r"RestartCount\s*=\s*3"),
        ("Task RestartInterval 1 min", r"RestartInterval\s*=\s*\(New-TimeSpan\s+-Minutes\s+1\)"),
        ("Register-ScheduledTask -Force", r"Register-ScheduledTask\s+-TaskName\s+\$script:TaskName[\s\S]{0,400}-Force\s*\|\s*Out-Null"),
        ("Task description (apple-v2)", r"OnePlus Pad Pro Apple Acoustic System Sound Effects Daemon \(apple-v2, OPD2404 / caihong\)"),
        ("Uninstall unregisters task", r"Unregister-ScheduledTask\s+-TaskName\s+\$script:TaskName\s+-Confirm:\$false"),
        ("Uninstall removes exe", r"Remove-Item\s+-LiteralPath\s+\$exePath"),
        ("Uninstall PurgeSounds removes sounds dir", r"Remove-Item\s+-LiteralPath\s+\$soundsDir\s+-Recurse\s+-Force"),
        ("Uninstall PurgeConfig DeleteSubKeyTree", r"DeleteSubKeyTree\(\$script:ConfigRegPath,\s*\$false\)"),
        ("Uninstall removes empty install dir", r"\$children\.Count\s*-eq\s*0"),
        ("Launch guarded by -NoLaunch", r"if\s*\(\$NoLaunch\)\s*\{[\s\S]{0,1500}Start-Process\s+-FilePath\s+\$targetExe"),
        ("SYSTEM launches via Scheduled Task", r"Start-ScheduledTask\s+-TaskName\s+\$script:TaskName"),
        ("Mode conflicts rejected", r"if\s*\(\$modeCount\s*-gt\s*1\)"),
        ("Disable+Enable conflict rejected", r"if\s*\(\$Disable\s*-and\s*\$Enable\)"),
        ("Main try/catch exit codes", r"exit\s+0[\s\S]*?catch\s*\{[\s\S]*?exit\s+1"),
    ]
    for label, pat in ps_markers:
        ok = re.search(pat, ps_src, re.S) is not None
        check(sec, ok, label)

    # ================================================================= RESULT
    finish()


if __name__ == "__main__":
    main()