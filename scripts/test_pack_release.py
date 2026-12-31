#!/usr/bin/env python3
"""Host unit/integration tests for scripts/pack_release.py.

The suite builds the release zip into an isolated temporary directory (never
touching dist/OnePlusPadPro-WoA-DriverPack-latest.zip) and verifies:

  1. install_all.ps1 GPU safety: Adreno750 defaults to stage-only
     (pnputil /add-driver WITHOUT /install) and only enables /install behind
     the explicit -LiveGpuHotSwap switch; a reboot-required banner is present.
  2. install_all.ps1 flushes the NTFS volume cache via
     `Write-VolumeCache -DriveLetter C` inside a try/catch after drivers & tools.
  3. Single-slot 3-in-1 UEFI lossless packer files + README are archived and
     SHA-256 verified in the zip, SHA256SUMS.txt and MANIFEST.json.
  4. The 192 MiB raw boot_a_tripleboot.img is NOT bundled and the zip stays
     lightweight (~56 MiB).
  5. Whole-pack integrity: SHA256SUMS.txt covers every member except itself.

Run: python3 scripts/test_pack_release.py
"""
from __future__ import annotations

import hashlib
import importlib.util
import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
PACK_RELEASE = ROOT / "scripts" / "pack_release.py"

SINGLE_SLOT_FILES = (
    "uefi/UEFI-caihong/scripts/pack_single_slot_boot.py",
    "uefi/UEFI-caihong/BootShim/BootShim.Dualboot.S",
    "uefi/UEFI-caihong/out/BootShim.Dualboot.bin",
    "uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md",
)
SINGLE_SLOT_README = "uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md"


def load_pack_release_module():
    spec = importlib.util.spec_from_file_location("pack_release_under_test", PACK_RELEASE)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def parse_sha256sums(text: str) -> dict[str, str]:
    entries: dict[str, str] = {}
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        assert m is not None, f"malformed SHA256SUMS line: {line!r}"
        entries[m.group(2).strip()] = m.group(1).lower()
    return entries


class PackReleaseBuildTests(unittest.TestCase):
    """Builds the pack once into a temp dir and inspects every requirement."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.tmpdir = tempfile.TemporaryDirectory(prefix="caihong_pack_release_test_")
        cls.zip_path = Path(cls.tmpdir.name) / "OnePlusPadPro-WoA-DriverPack-test.zip"
        cls.proc = subprocess.run(
            [sys.executable, str(PACK_RELEASE), "--out", str(cls.zip_path)],
            cwd=str(ROOT),
            capture_output=True,
            text=True,
            timeout=600,
        )
        if cls.proc.returncode != 0:
            cls.tmpdir.cleanup()
            raise AssertionError(
                "pack_release.py failed with rc=%d\nSTDOUT:\n%s\nSTDERR:\n%s"
                % (cls.proc.returncode, cls.proc.stdout, cls.proc.stderr)
            )
        cls.zf = zipfile.ZipFile(cls.zip_path)
        cls.names = set(cls.zf.namelist())
        cls.ps_raw = cls.zf.read("install_all.ps1")
        cls.ps_text = cls.ps_raw.decode("utf-8-sig")
        cls.manifest = json.loads(cls.zf.read("MANIFEST.json").decode("utf-8"))
        cls.sums_text = cls.zf.read("SHA256SUMS.txt").decode("utf-8")
        cls.sums = parse_sha256sums(cls.sums_text)

    @classmethod
    def tearDownClass(cls) -> None:
        try:
            cls.zf.close()
        finally:
            cls.tmpdir.cleanup()

    # ------------------------------------------------------------------
    # 1. Adreno750 live GPU hot-swap protection
    # ------------------------------------------------------------------
    def test_install_ps_has_live_gpu_hot_swap_switch(self) -> None:
        self.assertRegex(self.ps_text, r"\[switch\]\$LiveGpuHotSwap")
        self.assertIn("-LiveGpuHotSwap", self.ps_text)
        # -SkipGpu and -LiveGpuHotSwap must be mutually exclusive.
        self.assertIn("$SkipGpu -and $LiveGpuHotSwap", self.ps_text)

    def test_adreno750_defaults_to_stage_only_and_install_gated_by_switch(self) -> None:
        text = self.ps_text
        marker = "} elseif ($name -eq 'Adreno750')"
        self.assertIn(marker, text)
        start = text.index(marker)
        # The Adreno750 branch ends when the shared pnputil invocation begins.
        end = text.index("$installFlag = ($mode -eq 'install')", start)
        block = text[start:end]

        live_idx = block.index("if ($LiveGpuHotSwap)")
        install_idx = block.index("$mode = 'install'", live_idx)
        else_idx = block.index("} else {", live_idx)
        stage_idx = block.index("$mode = 'stage'", else_idx)
        # Only the explicit -LiveGpuHotSwap branch selects install; default else selects stage.
        self.assertLess(live_idx, install_idx)
        self.assertLess(install_idx, else_idx)
        self.assertLess(else_idx, stage_idx)

        # Legacy -WithGpu must NOT force a live /install on its own.
        with_idx = block.index("if ($WithGpu)", else_idx)
        self.assertGreater(with_idx, else_idx)
        self.assertNotIn("$mode = 'install'", block[with_idx:])

        # The shared pnputil call still maps stage -> no /install, install -> /install.
        self.assertIn(
            "$installFlag = ($mode -eq 'install')\r\n"
            "        $res = Invoke-Pnputil -InfPath $inf -Install:$installFlag",
            text,
        )

    def test_adreno750_default_stage_sets_gpu_staged_and_reboot_banner(self) -> None:
        text = self.ps_text
        self.assertIn("$script:GpuStaged = $true", text)
        # Stage branch must announce reboot when Adreno750 is staged.
        self.assertRegex(
            text,
            r"if \(\$name -eq 'Adreno750'\) \{\s*\$script:GpuStaged = \$true\s*"
            r"Write-Log '【需要重启】Adreno750",
        )
        # Final prominent reboot-required banner for GPU stage-only.
        self.assertRegex(
            text,
            r"if \(\$script:GpuStaged\) \{\s*"
            r"Write-Log '=+' 'WARN'\s*"
            r"Write-Log '【需要重启】Adreno750 \(GPU\) 驱动默认仅暂存",
        )
        self.assertIn("Restart-Computer -Force", text)
        self.assertIn("黑屏", text)
        # StageOnly also records Adreno750 as staged.
        loop_start = text.index("foreach ($name in $DriverOrder)")
        stage_only_start = text.index("if ($StageOnly) {", loop_start)
        stage_only_end = text.index("$mode = 'install'", stage_only_start)
        self.assertIn("if ($name -eq 'Adreno750') { $script:GpuStaged = $true }",
                      text[stage_only_start:stage_only_end])

    # ------------------------------------------------------------------
    # 2. NTFS cache flush via Write-VolumeCache
    # ------------------------------------------------------------------
    def test_install_ps_write_volume_cache_inside_try_catch(self) -> None:
        text = self.ps_text
        self.assertIn("Write-VolumeCache -DriveLetter C", text)
        # Must be inside a safe try/catch helper (never bubbles a fatal error).
        m = re.search(
            r"function Flush-NtfsVolumeCache\s*\{\s*try\s*\{([\s\S]*?)\}\s*catch\s*\{",
            text,
        )
        self.assertIsNotNone(m, "Flush-NtfsVolumeCache try/catch helper missing")
        assert m is not None
        self.assertIn("Write-VolumeCache -DriveLetter C", m.group(1))
        self.assertIn("-ErrorAction Stop", m.group(1))
        # Helper is called at the end of Invoke-Main, after drivers and tools.
        driver_table = text.index("$rows | Format-Table")
        tools_call = text.index("$toolFailed = Invoke-DailyUxTools")
        flush_call = text.index("Flush-NtfsVolumeCache | Out-Null")
        fail_check = text.index("if ($failed -gt 0 -or $toolFailed -gt 0)")
        self.assertLess(driver_table, tools_call)
        self.assertLess(tools_call, flush_call)
        self.assertLess(flush_call, fail_check)

    def test_install_ps_encoding_and_line_endings(self) -> None:
        self.assertTrue(self.ps_raw.startswith(b"\xef\xbb\xbf"), "install_all.ps1 must be UTF-8 BOM")
        body = self.ps_raw[3:]
        self.assertNotIn(b"\n", body.replace(b"\r\n", b""), "install_all.ps1 must use CRLF only")

    # ------------------------------------------------------------------
    # 3. Single-slot 3-in-1 packer archived + SHA-256 verified
    # ------------------------------------------------------------------
    def test_single_slot_files_archived_byte_for_byte(self) -> None:
        for rel in SINGLE_SLOT_FILES:
            with self.subTest(path=rel):
                self.assertIn(rel, self.names, f"{rel} missing from release zip")
                src = ROOT / rel
                self.assertTrue(src.is_file(), f"{rel} missing from repo")
                archived = self.zf.read(rel)
                self.assertEqual(archived, src.read_bytes())
                digest = hashlib.sha256(archived).hexdigest()
                self.assertEqual(digest, hashlib.sha256(src.read_bytes()).hexdigest())
                self.assertIn(rel, self.sums, f"{rel} missing from SHA256SUMS.txt")
                self.assertEqual(self.sums[rel], digest)

    def test_single_slot_files_listed_in_manifest(self) -> None:
        ss = self.manifest.get("single_slot_packer")
        self.assertIsInstance(ss, dict, "MANIFEST.json missing single_slot_packer section")
        assert isinstance(ss, dict)
        self.assertEqual(ss.get("readme"), SINGLE_SLOT_README)
        files = ss.get("files")
        self.assertIsInstance(files, list)
        assert isinstance(files, list)
        by_path = {f["path"]: f for f in files}
        self.assertEqual(set(by_path), set(SINGLE_SLOT_FILES))
        for rel in SINGLE_SLOT_FILES:
            entry = by_path[rel]
            data = self.zf.read(rel)
            self.assertEqual(entry["size_bytes"], len(data))
            self.assertEqual(entry["sha256"], hashlib.sha256(data).hexdigest())
        self.assertEqual(ss.get("excluded_raw_images"), ["boot_a_tripleboot.img"])

    def test_single_slot_readme_is_concise_bilingual_guide(self) -> None:
        readme_repo = ROOT / SINGLE_SLOT_README
        self.assertTrue(readme_repo.is_file(), "SINGLE_SLOT_TRIPLEBOOT_README.md missing")
        text = self.zf.read(SINGLE_SLOT_README).decode("utf-8")
        for needle in (
            "boot_a",
            "sde",
            "GPT",
            "patch",
            "verify",
            "unpatch",
            "fastboot flash boot_a",
            "boot_a_tripleboot.img",
            "SHKYBAK1",
            "SILICIUM_UEFI.fd",
            "BootShim.Dualboot",
            "English quick guide",
        ):
            with self.subTest(needle=needle):
                self.assertIn(needle, text)
        self.assertIn("零 `sde` GPT 改动", text)
        self.assertIn("三合一", text)
        # README must be lightweight (a quick guide, not a dump).
        self.assertLess(readme_repo.stat().st_size, 16 * 1024)

    # ------------------------------------------------------------------
    # 4. Raw 192 MiB triple-boot image must NOT be bundled
    # ------------------------------------------------------------------
    def test_boot_a_tripleboot_img_not_bundled(self) -> None:
        self.assertFalse(
            any(Path(n).name == "boot_a_tripleboot.img" for n in self.names),
            "boot_a_tripleboot.img must never be bundled in the release zip",
        )
        img_entries = {n for n in self.names if n.lower().endswith(".img")}
        self.assertEqual(
            img_entries,
            {"uefi/UEFI-caihong.img", "uefi/UEFI-caihong-s0ix-test.img"},
        )
        # No archive member should be anywhere near the 192 MiB raw image size.
        sizes = {n: self.zf.getinfo(n).file_size for n in self.names}
        max_member = max(sizes, key=sizes.__getitem__)
        self.assertLess(sizes[max_member], 64 * 1024 * 1024,
                        f"unexpected huge member {max_member}: {sizes[max_member]} B")

    def test_single_slot_archived_files_are_lightweight_and_zip_stays_compact(self) -> None:
        total_ss = sum(self.zf.getinfo(rel).file_size for rel in SINGLE_SLOT_FILES)
        self.assertLess(total_ss, 512 * 1024, "single-slot archive files should stay lightweight")
        zip_size = self.zip_path.stat().st_size
        self.assertGreater(zip_size, 40 * 1024 * 1024, "release zip unexpectedly small")
        self.assertLess(zip_size, 64 * 1024 * 1024,
                        f"release zip too large ({zip_size / (1024 * 1024):.2f} MiB); "
                        "raw boot_a_tripleboot.img likely leaked into the pack")
        # Manifest must not advertise the raw image as a bundled file.
        dump = json.dumps(self.manifest, ensure_ascii=False)
        self.assertNotIn('"path": "uefi/UEFI-caihong/out/boot_a_tripleboot.img"', dump)

    # ------------------------------------------------------------------
    # 5. Whole-pack integrity and manifest sanity
    # ------------------------------------------------------------------
    def test_sha256sums_covers_every_zip_member_and_matches_bytes(self) -> None:
        expected_names = self.names - {"SHA256SUMS.txt"}
        self.assertEqual(set(self.sums), expected_names)
        for name in sorted(expected_names):
            with self.subTest(member=name):
                digest = hashlib.sha256(self.zf.read(name)).hexdigest()
                self.assertEqual(self.sums[name], digest)

    def test_manifest_contains_gpu_policy_and_flush_note(self) -> None:
        self.assertEqual(self.manifest["driver_count"], 13)
        self.assertEqual(len(self.manifest["drivers"]), 13)
        names = [d["name"] for d in self.manifest["drivers"]]
        self.assertIn("Adreno750", names)
        policy = self.manifest.get("gpu_driver_policy")
        self.assertIsInstance(policy, dict)
        assert isinstance(policy, dict)
        self.assertEqual(policy.get("driver"), "Adreno750")
        self.assertEqual(policy.get("live_hot_swap_switch"), "-LiveGpuHotSwap")
        self.assertIn("stage-only", policy.get("default_action", ""))
        self.assertIn("Write-VolumeCache", self.manifest.get("ntfs_cache_flush", ""))
        examples = " ".join(self.manifest.get("install_examples", []))
        self.assertIn("-LiveGpuHotSwap", examples)

    def test_list_mode_is_read_only_and_mentions_single_slot_files(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(PACK_RELEASE), "--list"],
            cwd=str(ROOT),
            capture_output=True,
            text=True,
            timeout=120,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("--list 仅预览", proc.stdout)
        self.assertIn("单槽位 boot_a 三合一打包工具", proc.stdout)
        self.assertIn("pack_single_slot_boot.py", proc.stdout)

    # ------------------------------------------------------------------
    # 6. Optional single-slot collection semantics ("when present")
    # ------------------------------------------------------------------
    def test_collect_single_slot_files_skips_missing_gracefully(self) -> None:
        mod = load_pack_release_module()
        with tempfile.TemporaryDirectory(prefix="caihong_single_slot_opt_") as td:
            tmp_root = Path(td)
            present = tmp_root / SINGLE_SLOT_FILES[0]
            present.parent.mkdir(parents=True, exist_ok=True)
            present.write_bytes(b"#!/usr/bin/env python3\n")
            with mock.patch.object(mod, "ROOT", tmp_root):
                collected = mod.collect_single_slot_files()
            self.assertEqual([c["path"] for c in collected], [SINGLE_SLOT_FILES[0]])
            self.assertEqual(collected[0]["sha256"], hashlib.sha256(present.read_bytes()).hexdigest())


if __name__ == "__main__":
    unittest.main(verbosity=2)
