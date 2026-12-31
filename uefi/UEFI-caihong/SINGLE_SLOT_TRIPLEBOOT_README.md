# 单槽位 `boot_a` 三合一无损引导打包指南 / Single-Slot 3-in-1 UEFI Lossless Packer

> 适用：OnePlus Pad Pro（OPD2404 / `caihong` / Qualcomm SM8650）
> 打包器：`uefi/UEFI-caihong/scripts/pack_single_slot_boot.py`（仅 Python 3 标准库）

## 原理 / How it works

- 在原厂 `boot_a`（192 MiB，Android Boot Image v4，未压缩 ARM64 Linux Image，`ramdisk_size=0`）内**原地无损**打包三套引导：
  - **ColorOS / Android**：保持原厂 HyperOS 内核 `.text` 原封不动，仅用 `BootShim.Dualboot.bin`（≤ 4 KiB）覆盖内核 Image 头 + PE/EFI stub 头 + NOP 填充区；`_KernelStart` 仍跳回原厂 `primary_entry`，`x0..x3` 保持原样。
  - **Windows 11 ARM64 (WoA) / macOS (UniXNU)**：`SILICIUM_UEFI.fd`（4 MiB）追加在内核载荷 4 KiB 对齐偏移处，由 BootShim 搬运到 `0xA7100000` 后跳转，进入 **Sharky Boot Menu**，再链式启动 Windows 或 macOS / 其它 EFI。
  - **一次性槽位邮箱**：正常冷启动进入 UEFI 菜单；在菜单选择“重启回 ColorOS”时，UEFI 向 PMK8550 SDAM2（PPID `0x085`，`0x70..0x73`）写入一次性魔数 `0x594B4853`（`"SHKY"`）并冷复位；BootShim 命中后立即清零并跳回同槽位原厂内核，下一次重启自动回到默认 UEFI 菜单。
- 原分区未使用的零空间内嵌自校验备份块（`SHKYBAK1`），保存原始 boot 页 0、内核前缀、被 FD 覆盖的 4 MiB 及 AVB0/AVBf 元数据；`unpatch` 可**逐字节还原**原始 `boot_a.img`（SHA-256 校验）。
- 打包器同步重定位 AVB0 `AvbHashDescriptor` 与 `AVBf` footer 并重算摘要，使 Qualcomm ABL `libavb` 接受扩容后的合并载荷。

## 零 `sde` GPT 改动 / Zero `sde` GPT modification

- 只操作 `boot_a` 分区镜像本身，**不修改 `sde` 的 GPT**、不切换 A/B 槽属性、不触碰 `boot_b`、`super`、`userdata`、`unixnu-*` 或 `WinShengGptGuard` 保护区。
- 不重新分区、不依赖 root；刷写仅一条命令写入 `boot_a`。

## 用法 / Commands

依赖：原厂 `boot_a.img`（如 `device_dump/partitions/boot_a.img`）、`BootShim.Dualboot.bin`、`SILICIUM_UEFI.fd`（4 MiB）。

```bash
# （可选）从源码重建 BootShim.Dualboot.bin
make -C uefi/UEFI-caihong/BootShim all

# patch：生成单槽位三合一 boot_a_tripleboot.img（192 MiB，不随驱动包分发）
python3 uefi/UEFI-caihong/scripts/pack_single_slot_boot.py patch \
  --stock-boot device_dump/partitions/boot_a.img \
  --shim uefi/UEFI-caihong/out/BootShim.Dualboot.bin \
  --fd uefi/UEFI-caihong/out/SILICIUM_UEFI.fd \
  --out uefi/UEFI-caihong/out/boot_a_tripleboot.img

# verify：校验 BootShim 头/入口、FD 区域、AVB0/AVBf 与备份块
python3 uefi/UEFI-caihong/scripts/pack_single_slot_boot.py verify \
  --boot uefi/UEFI-caihong/out/boot_a_tripleboot.img \
  --fd uefi/UEFI-caihong/out/SILICIUM_UEFI.fd

# unpatch：从备份块逐字节还原原始 stock boot_a.img（SHA-256 必须与原厂一致）
python3 uefi/UEFI-caihong/scripts/pack_single_slot_boot.py unpatch \
  --boot uefi/UEFI-caihong/out/boot_a_tripleboot.img \
  --out uefi/UEFI-caihong/out/boot_a_restored.img
```

- `patch` 也可直接输入已打补丁的镜像：先从内嵌备份还原原始字节，再换入新的 `SILICIUM_UEFI.fd` 重新无损打包（升级 UEFI 用）。
- 默认分区预算 `--max-partition-bytes 0xC000000`（192 MiB / 201326592 B），与 OPD2404 `boot_a` 实际容量一致。

## 刷写与一键恢复 / Flash & 1-command recovery

```bash
# 仅刷入 boot_a（绝不刷 boot_b 或 sde GPT）
fastboot flash boot_a uefi/UEFI-caihong/out/boot_a_tripleboot.img

# 一键恢复原厂 ColorOS 引导（恢复后与原厂 boot_a 逐字节一致）
fastboot flash boot_a device_dump/partitions/boot_a.img
# 或刷入 unpatch 还原出的镜像：
fastboot flash boot_a uefi/UEFI-caihong/out/boot_a_restored.img

# 临时试跑 UEFI（纯内存，不写任何分区）
fastboot boot dist/UEFI-caihong.img
```

> 驱动包 zip 仅归档轻量打包脚本、BootShim 源码/二进制与本 README（合计 ~60 KiB）；**不包含 192 MiB 的 `boot_a_tripleboot.img`**，请用上述 `patch` 命令在本地生成。

## English quick guide

- **Single-slot 3-in-1**: the stock OPD2404 `boot_a` (Boot Image v4, uncompressed ARM64 Linux Image, `ramdisk_size=0`) is patched in place losslessly. `BootShim.Dualboot.bin` (≤ 4 KiB) overlays only the kernel Image/PE header + NOP sled, keeping stock HyperOS `.text` untouched; `SILICIUM_UEFI.fd` (4 MiB) is appended at the 4 KiB-aligned end of the kernel payload. BootShim checks a one-shot PMK8550 SDAM2 mailbox (`0x594B4853` `"SHKY"`): absent → copies the FD to `0xA7100000` and enters Sharky Boot Menu (Windows 11 WoA / macOS UniXNU / other EFI); present → clears it and jumps to the stock HyperOS entry in the same slot (ColorOS).
- **Zero `sde` GPT modification**: no partition table change, no A/B slot switch, no touch to `boot_b`, `super`, `userdata` or `unixnu-*`. Only `boot_a` is written.
- **Lossless backup**: a self-contained `SHKYBAK1` block in unused zero space stores the original header, kernel prefix, the overwritten 4 MiB and AVB metadata; `unpatch` restores the stock `boot_a.img` byte-for-byte with SHA-256 verification. AVB0 `AvbHashDescriptor` and `AVBf` are relocated and re-hashed for the merged payload.
- **Commands**: `pack_single_slot_boot.py patch|verify|unpatch`; flash with `fastboot flash boot_a boot_a_tripleboot.img`. **1-command recovery**: `fastboot flash boot_a boot_a.img` (or the `unpatch`-restored image).
- The 192 MiB `boot_a_tripleboot.img` is intentionally **not** bundled in the release zip; regenerate it locally with the `patch` command.
