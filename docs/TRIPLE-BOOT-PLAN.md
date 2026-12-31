# OnePlus Pad Pro (`caihong` / `OPD2404`) 安卓 + macOS (UniXNU) + Windows 11 ARM64 三系统方案

> **最高原则**：全程**不破坏**现有的 ColorOS `userdata` (`sda14`) 与 macOS UniXNU 分区 (`sda15 unixnu-boot`、`sda16 unixnu-root`、`sda17 unixnu-data`)。在 Windows 11 ARM64 完成首次桌面验证并装好 `WinShengGptGuard.sys` 前，UEFI 仅通过 `fastboot boot` 临时从内存启动，不覆盖 `boot_a` / `boot_b`。

---

## 1. 当前实机 `sda` 分区现状（已实测提取）

总容量：`507.0 GB`（`472.2 GiB`，4K 逻辑扇区 `sda`）：

| 分区 | 名称 | 容量 | 用途 | 处理策略 |
| :--- | :--- | :--- | :--- | :--- |
| `sda1..13` | `ssd`, `persist`, `misc` (LBA `8200`), `super` 等 | ~14.3 GiB | ColorOS 系统与固件元数据 | **绝对不动** |
| `sda14` | `userdata` | **128.8 GiB** | ColorOS 用户数据 | **保留**（不破坏） |
| `sda15` | `unixnu-boot` | **1.0 GiB** | macOS UniXNU 引导 | **绝对保留** |
| `sda16` | `unixnu-root` | **17.0 GiB** | macOS UniXNU 系统根分区 | **绝对保留** |
| `sda17` | `unixnu-data` | **311.0 GiB** | macOS UniXNU 数据分区（位于 `sda` 末尾） | **保留现有数据，仅按需安全无损缩容尾部腾出空间**（或后续选择外置/独立分区） |

---

## 2. 推荐三系统分区与引导架构

### 2.1 分区规划（新增 2 个末尾分区：`sda18` + `sda19`）

在 `sda17` (`unixnu-data`, 311 GiB) 尾部腾出 **约 80 ~ 120 GiB**（例如保留 `unixnu-data` 210 GiB，腾出 100 GiB 给 Windows）：

| 新增分区 | GPT 名称 | 文件系统 | 建议容量 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| `sda18` | `esp` | FAT32 (4K 簇) | **512 MiB** | Windows EFI System Partition（存放 `EFI\Microsoft\Boot\bootmgfw.efi` 与 `BCD`） |
| `sda19` | `win` | NTFS (4K 簇) | **80 ~ 120 GiB** | Windows 11 ARM64 系统盘（`C:\`） |

> **关键安全注意事项**：
> 1. `sda17` (`unixnu-data`) 的缩容**必须在对应文件系统支持无损缩容的前提下进行**（先在实机确认 `sda17` 文件系统类型及已用空间，并提前备份重要数据；若是 APFS 容器，可在 macOS 内使用 `diskutil apfs resizeContainer` 缩小容器后再调整 GPT 结束 LBA；若是 ext4/其他，可在 Recovery/Android 下用 `resize2fs` 无损缩容）。
> 2. **切勿直接移动 `sda15`/`sda16`/`sda17` 的起始 LBA**，只缩 `sda17` 尾部，这样 macOS 与 ColorOS 的现有分区偏移全部保持不变！
> 3. **禁止使用 Windows 自带的磁盘管理工具修改 `sda` 分区表**：本机 UFS 为 4K 扇区且存在大量 Android/macOS 分区，Windows 安装完成后必须加载我们编译的 **`WinShengGptGuard.sys`**（默认已包含在首批驱动包内），它在内核层拦截对 `sda` 保护区与 GPT 头的误写操作。

### 2.2 三系统引导共存机制

- **ColorOS (Android 16)**：保留在当前槽位 `boot_a`（默认开机直接进 ColorOS）。
- **macOS (UniXNU)**：保持您原有的启动方式（`boot_b` 或 UniXNU 引导方式），**不修改** `unixnu-boot` / `unixnu-root` / `unixnu-data`。
- **Windows 11 ARM64 (`SharkyWoA-caihong`)**：
  - **Bring-up 阶段（当前推荐）**：电脑连接 USB 2.0 线，执行 `fastboot boot dist/UEFI-caihong-test.img`（纯内存运行，不写任何分区，且带 Gunyah 900s 硬件看门狗兜底），进入 **Sharky Boot Menu** 后音量键选择 Windows 启动。
  - **稳定日用阶段**：后续也可选择将 `UEFI-caihong.img` 刷入空闲引导方式或通过 Android Root App 临时切换；且 Sharky Boot Menu 本身已内置 `ColorOS` 切槽/重启项与 `Fastboot` 项，不会锁死三系统。

---

## 3. Windows 11 ARM64 镜像准备与驱动离线注入流程

### 3.1 获取 Windows 11 ARM64 ISO
建议下载官方 **Windows 11 24H2 / 25H2 ARM64** 简体中文 ISO（可从 [Microsoft 官方 ARM64 下载页](https://www.microsoft.com/software-download/windows11arm64) 或 UUP dump 获取），下载后将 `.iso` 放在 Mac 任意目录并告知路径即可。

### 3.2 首批已就绪的 ARM64 驱动与固件清单（位于 `dist/`）

| 产物 | 路径 | 用途 | ACPI HWID / 说明 |
| :--- | :--- | :--- | :--- |
| 纯净版 UEFI | `dist/UEFI-caihong.img` | 日用 UEFI 镜像（无调试青色条/日志遮挡） | Android Boot Image v4 |
| 安全测试版 UEFI | `dist/UEFI-caihong-test.img` | 带 Gunyah WDT 900s 看门狗 + 失败自动进 Fastboot | 首次点亮 Win11 必用 |
| 测试签名证书 | `dist/cert/wincaihong_test.cer` | 必须导入 Windows `ROOT` & `TrustedPublisher` | CN=`WinCaihongTest2026` |
| GPT 保护过滤驱动 | `dist/drivers/WinShengGptGuard/` | 防止 Windows 破坏 Android/macOS 4K GPT 分区表 | 磁盘上层过滤驱动 |
| 触控与笔驱动 | `dist/drivers/NovatekTouch/` | CSOT NT36532 (3000×2120, SPI4 GPIO 48-51, IRQ 162) | `ACPI\NVTK3653` |
| 4域调频与温控 | `dist/drivers/SM8550Perf/` | SM8650 5域 EPSS (L3+2+3+2+1) + 15路 TSENS + S0ix | `ACPI\CAIH0001` |
| 物理按键驱动 | `dist/drivers/ShengKeys/` | 电源键 + 音量+ (PON RESIN) + 音量- (PM8550 GPIO6) | `ACPI\CAIH0002` |
| 电池类驱动 | `dist/drivers/QcomPower/` | 9510 mAh / 36,994 mWh 电池上报（Phase 3 接 ADSP） | `ACPI\CAIH0003` |

### 3.3 拿到 ISO 后的自动化部署步骤（由本机直接执行）
1. 在 Mac 上挂载 ISO，用 `wimlib-imagex` 解压 `install.wim` / `install.esd`（或制作轻量 WinPE 注入首批 5 个驱动）并生成 `BCD`（自动开启 `testsigning on` 与 `nointegritychecks on`）。
2. 检查平板当前 `sda17` 文件系统与已用容量，经您确认后无损划出 `sda18 (esp)` 与 `sda19 (win)`。
3. 写入 Windows 11 ARM64 系统文件、ESP 引导文件、测试证书注册表项以及 `dist/drivers/` 首批 5 个签名驱动（同时配置 `WinShengGptGuard` 为引导期加载的磁盘过滤驱动）。
4. 使用 `fastboot boot dist/UEFI-caihong-test.img` 首次实机启动 Windows 11 ARM64 桌面！

---

## 4. Phase 3 后续硬件完善路线（首次进入 Win11 桌面后推进）
1. **Wi-Fi 7 & 蓝牙 5.3 (`WCN7850`)**：在 UEFI 中补齐 SM8650 `CaihongPcie0Dxe`（QMP PCIe0 PHY + GCC 时钟初始化），再移植 `QcomWcn7850` / `QcomBt7850`。
2. **GPU 硬件加速 (`Adreno 750`)**：适配 SM8650 Adreno 750 WDDM KMD + Mesa Turnip + DXVK/VKD3D。
3. **扬声器音频与磁吸键盘**：适配 `WCD939x` + 6× `AW882xx` 智能功放，以及 OnePlus 磁吸键盘 (`tinno,pogo_keyboard`, `ttyHS5`, GPIO 14/137)。
