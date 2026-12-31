# 一加平板 Pro（OPD2404 / SM8650）Windows 11 ARM64 部署说明

> [!WARNING]
> 本项目**不提供全自动电脑端分区/刷机脚本**，请在充分理解每一步操作的前提下手动部署，并务必提前备份原厂分区。  
> **核心红线**：全程**只允许在 UFS LUN0（`sda`）的 `userdata` 末尾划分空间**，**严禁修改 LUN4（`sde`）或其它系统槽位分区表**。

---

## 1. 前置准备

1. **已解锁 Bootloader** 的一加平板 Pro（国行 `OPD2404`，SM8650，16 GB 机型已实测验证）。
2. 一台电脑（Windows / macOS / Linux），已安装 `adb`、`fastboot` 及可用的 TWRP / Recovery 环境。
3. **官方 Windows 11 ARM64 镜像**（推荐 24H2 / 25H2 `install.wim` 或 ISO）。
4. 从本仓库 **Releases** 下载 `OnePlusPadPro-WoA-DriverPack-latest.zip` 并解压，里面包含：
   - 13 个适配 SM8650 的签名驱动（`drivers/`）与测试证书（`cert/wincaihong_test.cer`）
   - UEFI 镜像（`uefi/UEFI-caihong.img`）及单槽位三合一打包脚本（`uefi/UEFI-caihong/scripts/pack_single_slot_boot.py`）
   - 平板内安装脚本（`Update-OnTablet.bat` / `install_all.ps1`）与控制面板/调优工具（`tools/`）
5. 如需 Wi-Fi 7，请另行准备高通 FastConnect 7800（WCN7850，`PCI\VEN_17CB&DEV_1107`）ARM64 驱动；如使用原厂固件依赖（如 ADSP `adsp.mdt/b*`、WCN7850 蓝牙 `hmtbtfw20.tlv`/`hmtnv20.bin`），可从本机安卓 `/vendor/firmware_mnt` 提取。

---

## 2. 强制备份原厂分区（切勿跳过）

在 TWRP 或已 Root 的安卓 Shell 中，先将原厂 `boot_a` 与 LUN0 GPT 备份到电脑安全位置：

```bash
adb shell su -c "dd if=/dev/block/by-name/boot_a of=/sdcard/boot_a_stock.img bs=1m"
adb shell su -c "sgdisk --backup=/sdcard/gpt_sda_stock.bin /dev/block/sda"
adb pull /sdcard/boot_a_stock.img ./
adb pull /sdcard/gpt_sda_stock.bin ./
```

如后续任何时候想恢复纯安卓单系统，进入 Fastboot 刷回 `boot_a_stock.img` 即可：
```bash
fastboot flash boot_a boot_a_stock.img
```

---

## 3. 在 LUN0（`sda`）划分 Windows 分区

OPD2404 的 UFS 逻辑扇区大小为 **4096 字节（4K）**，在 TWRP 下使用 `parted` 或 `sgdisk` 缩减 `sda` 末尾的 `userdata`（注意缩减 `userdata` 会清空安卓用户数据，请提前备份个人文件），新增两个分区：

1. **ESP 引导分区**（建议 `512 MiB`，FAT32，GPT 类型 `EF00` / 标记 `esp`，卷标 `ESP`）
2. **Windows 主分区**（建议 `>= 64 GiB`，NTFS，GPT 类型 `0700`，卷标 `WIN11`）

完成后在 TWRP 下格式化对应分区（`mkfs.fat -F32` 与 `mkfs.ntfs -f`），并**切勿改动 `sde`（LUN4）上的任何分区**。

---

## 4. 释放 Windows 11 ARM64 镜像并配置引导

可通过以下任一方式将系统释放到 `WIN11` 分区（盘符假设 Windows 分区为 `W:`，ESP 为 `S:`）：

### 方式 A：通过 TWRP MSC 大容量存储模式连接 Windows 电脑操作（推荐）
1. 在 Windows 管理员命令行查看镜像索引并释放：
   ```cmd
   dism /Get-WimInfo /WimFile:install.wim
   dism /Apply-Image /ImageFile:install.wim /Index:1 /ApplyDir:W:\
   ```
2. 写入 UEFI 引导文件：
   ```cmd
   bcdboot W:\Windows /s S: /f UEFI
   ```
3. 启用测试签名（加载开源测试签名驱动必需）：
   ```cmd
   bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on
   bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} nointegritychecks on
   ```
4. 将解压后的 `OnePlusPadPro-WoA-DriverPack-latest` 整个目录复制到 `W:\WinCaihong\DriverPack\`，并将需要离线加载的存储/基础驱动（或进系统后安装）提前准备好；若需要离线导入测试证书与驱动，可参考 `scripts/WinCaihongPeInstall.cmd`。

---

## 5. 无损试启 UEFI 与刷入单槽位引导

### 第一步：先用内存启动验证（不写入闪存）
平板进入 Fastboot 后，先执行内存无损启动：
```bash
fastboot boot uefi/UEFI-caihong.img
```
确认能正常进入 Windows 11 OOBE / 桌面后，再考虑固化到 `boot_a`。

### 第二步：单槽位 `boot_a` 打包（零 GPT 改动）
若需要平时开机直接选系统（Windows 11 / 原生 macOS 27 / ColorOS 16 / Fastboot）而**不改写任何分区表**，请按 [SINGLE_SLOT_TRIPLEBOOT_README.md](../uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md) 使用 `pack_single_slot_boot.py` 将原厂 `boot_a_stock.img` 与 `SILICIUM_UEFI.fd` 打包为单槽位 `boot_a_tripleboot.img` 并刷入 `boot_a`：
```bash
fastboot flash boot_a boot_a_tripleboot.img
```

---

## 6. 进入 Windows 后的驱动安装与日常配置

1. 打开 `C:\WinCaihong\DriverPack\`，双击 **`Update-OnTablet.bat`**（或管理员 PowerShell 执行 `.\install_all.ps1`）：
   - 脚本会自动校验全部 93 个文件的 `SHA256SUMS.txt`；
   - 自动导入测试证书 `wincaihong_test.cer` 到 `LocalMachine\Root` 与 `TrustedPublisher`；
   - 按顺序安装全部 13 个驱动（**`Adreno750` 默认仅预装到驱动库、不在线热重载，避免黑屏**）；
   - 结束时自动调用 `Write-VolumeCache -DriveLetter C` 强制刷盘。
2. 如需同时安装平板控制面板与日常优化（Edge 4K60 硬解、Modern Standby 省电策略、声道随屏旋转等）：
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithDailyUx -InstallControlCenter
   ```
3. **正常重启一次平板**，让 `Adreno750` 与 `WinShengGptGuard` 生效。
4. （可选）从安卓提取 ADSP 与蓝牙固件放到 Windows 对应目录：
   - ADSP：`C:\Windows\System32\drivers\caihong_adsp\`（`adsp.mdt` / `adsp.b*` / `adsp_dtb.mdt` / `adsp_dtb.b*`）
   - 蓝牙：`C:\Windows\System32\drivers\qca\`（`hmtbtfw20.tlv` / `hmtnv20.bin`）
   - Wi-Fi 7：安装高通 FastConnect 7800 ARM64 驱动包。

---

## 7. 恢复纯安卓单系统

1. 进入 Fastboot，刷回第 2 步备份的原厂 `boot_a_stock.img`：
   ```bash
   fastboot flash boot_a boot_a_stock.img
   fastboot reboot
   ```
2. 如需回收 `sda` 上分给 Windows 的空间，在 TWRP 中删除 `ESP` 与 `WIN11` 分区并重建/格式化 `userdata`（或还原 `gpt_sda_stock.bin` 后格式化 `userdata`）。
