# OnePlusPadPro-WoA

一加平板 Pro（国行 `OPD2404` / `OP5D77L1` / `caihong`，高通骁龙 8 Gen 3 `SM8650`）的 Windows 11 ARM64 社区移植项目。

> [!CAUTION]
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

> [!IMPORTANT]
> **非官方社区移植声明**：本项目为面向一加平板 Pro（`OPD2404`）的独立社区移植版本，**并非 SharkyWoA 官方仓库**，与上游作者无官方隶属关系。核心 Windows 驱动、UEFI 框架与硬件资料主要移植/参考自 **[SharkyWoA-sheng](https://github.com/SharkyWoA/SharkyWoA-sheng)**、**[UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong)** 与 **[Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)**，项目严格遵循上游 **`AGPL-3.0-or-later`** 开源协议；第三方版权与许可细则详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

---

## 一、上游致谢与代码来源

本项目能够在一加平板 Pro 上跑通，离不开以下上游开源项目的扎实基础，特此致谢：

- **[SharkyWoA](https://github.com/SharkyWoA)（[SharkyWoA-sheng](https://github.com/SharkyWoA/SharkyWoA-sheng)，`AGPL-3.0-or-later`）**：
  - UEFI 与基础框架：[UEFI-sheng](https://github.com/SharkyWoA/UEFI-sheng)、[SM8550Kit](https://github.com/SharkyWoA/SM8550Kit)
  - GPU 与图形用户态：[Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD)、[Adreno740-UMD-Mesa](https://github.com/SharkyWoA/Adreno740-UMD-Mesa)、[Adreno740-D3D11-DXVK](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK)、[Adreno740-D3D12-VKD3D](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D)
  - 内核驱动：[QcomPower](https://github.com/SharkyWoA/QcomPower)、[SM8550Perf](https://github.com/SharkyWoA/SM8550Perf)、[QcomAudio](https://github.com/SharkyWoA/QcomAudio)、[QcomIris](https://github.com/SharkyWoA/QcomIris)、[QcomCamera](https://github.com/SharkyWoA/QcomCamera)、[QcomSensors](https://github.com/SharkyWoA/QcomSensors)、[QcomUsb](https://github.com/SharkyWoA/QcomUsb)、[QcomWcn7850](https://github.com/SharkyWoA/QcomWcn7850)、[NovatekTouch](https://github.com/SharkyWoA/NovatekTouch)、[GptGuard](https://github.com/SharkyWoA/GptGuard)
- **[UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong)**：提供了 OPD2404 内存映射与外设地址、双 KTZ8866 背光寄存器与 CSOT-NT36532 原厂光学亮度表、6× AW88261 音频功放配置、一加官方 Tinno 磁吸键盘单线协议，以及三系统引导中 macOS 27（`DarwinBootPkg` / `UniXNUPkg`）的加载接口。
- **[Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)**（`LanaiPkg` / SM8650）与 **Microsoft Project Mu / EDK2**：提供 SM8650 平台基础 UEFI/ACPI 底座。

---

## 二、核心硬件适配进展

### 1. GPU 与显示（`Adreno750 v1.3.5.0`）
- 基于 `SharkyWoA/Adreno740-KMD` 及 Mesa/DXVK/VKD3D 移植适配至 SM8650 Adreno 750 与 DPU10。
- 支持 **3000×2120 @ 144 Hz** 面板输出、MPO 合成、D3D11 / D3D12 / Vulkan / OpenGL / OpenCL（ARM64 与 x86 WOW64）。
- 接入性能档位联动 DCVS 频率上限（500 / 720 / 903 MHz），并基于 OPD2404 原厂屏幕实测曲线采用 CIE 1931 `L*` 感知线性背光查表（2.33 → 600.2 nits）。

### 2. 硬件视频解码（`QcomIris v2.6.9.5`）
- 基于 `SharkyWoA/QcomIris` 适配 SM8650 Iris VPU 3.3（`vpu33_4v.mbn` + MFT）。
- 支持 H.264 / HEVC / AV1 DXVA 硬件解码与零拷贝（Zero-Copy）路径，配合 `OptimizeEdge4K60.ps1` / `Configure4K60Players.ps1` 可用于日常 4K60 视频播放。

### 3. 电源管理、温控与充电（`QcomPower v2.6.5.0` + `SM8550Perf v2.5.1.0`）
- **`SM8550Perf`**：适配 SM8650 4 域（2+3+2+1）EPSS CPU DVFS 与 15 路 TSENS 温控，提供省电 / 均衡 / 性能三档功耗策略。
- **`QcomPower`**：负责 ADSP 启动与 PMIC GLINK 通讯，提供 9510 mAh 电池电量与充放电功率上报、SC8547A 硬件旁路充电控制、双 KTZ8866 背光以及 PMK8550 SDAM2 引导切换邮箱。
- **Modern Standby（S0ix）与过夜防掉电**：保留 CPU0..7 静态 `_LPI`（对齐 `SharkyWoA-sheng` 稳定方案，不注入第三方 PEP 驱动），配套 `OptimizeModernStandby.ps1` 关闭电池待机联网与 WoWLAN，并提供可选的 `ConfigureStandbyAutoShutdown.ps1`（默认电池连续息屏待机 45 分钟后自动刷盘并安全关机，避免无 PEP0 场景下整夜耗尽电量）。

### 4. 外设、声学与连接
- **触控与手写笔（`NovatekTouch v2.8.6.0`）**：适配 NT36532 SPI，支持 10 指触控、16384 级压感笔及霍尔合盖防误触。
- **官方磁吸键盘（`CaihongPogo v1.2.8.0`）**：独立适配 OPD2404 Tinno 单线 UART 协议，支持键盘、Windows 精密触控板（PTP）、霍尔合盖唤醒、息屏键盘休眠（`pogoSleepCover`）、标准 HID 亮度 OSD 以及顶排语音/截图/锁屏快捷键；键盘拔下切蓝牙后可通过配套桥接维持精密触控板手势。
- **音频（`CaihongAudio v1.2.9.0`）**：基于 ADSP AudioReach 驱动 6 颗 AW88261 扬声器与双麦，支持横竖屏声道跟随。
- **USB-C（`QcomUsb v2.6.5.0`）**：支持 USB 3.2 Host / 正反插 / 闲置 PHY LPM；针对拓展坞下的低速/全速 HID 及网银 U 盾做了 TT Split 与 USB2 LPM 防休眠保护，并修复了空载开机 `USB\ROOT_HUB30` Code 43 问题。
- **无线、传感器与相机**：WCN7850 Wi-Fi 7（预编译外部包）+ Bluetooth 5.3（`QcomBt7850 v2.2.5.1`，支持 A2DP/HFP）、ADSP 传感器中枢（ALS/加速度计/陀螺仪，`QcomSensors v3.0.10.0`）、前后双摄（`QcomCamera v5.1.0.0`，基础出图可用）。

### 5. 单槽位多系统引导（不修改 GPT）
- 基于 `UEFI-sheng`、`Mu-Silicium` 与 `UniXNU-caihong` 的 `DarwinBootPkg`，支持将 Windows 11 / macOS 27 / ColorOS 16 / Fastboot 集成在单个 `boot_a` 引导菜单中。
- 系统间一键切换通过 PMK8550 SDAM2 硬件邮箱传递目标，**不改写 UFS 分区表**，详见 [uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md](uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md)。

---

## 三、平板控制面板（Caihong Control Center）

配套的轻量 C# WinForms 托盘工具（`tools/CaihongControlCenter/`），专注于 Windows 端日常硬件管理：调节性能档位、查看实时功耗与温度、控制旁路充电、调节 CIE `L*` 亮度与色温、管理蓝牙触控板桥接及状态报告导出（出于公开版安全考虑，已移除控制面板内的跨系统一键切换按钮）；同时提供一个可选的网银兼容开关（配合 `QcomUsb` 与 `OptimizeBankEBank.ps1` 配置 Edge IE 模式，便于在拓展坞下使用农行/工行/邮储等实体 U 盾）。

### 主面板实机截图
![Caihong Control Center 主面板实机截图](docs/images/control-center-dashboard.png)

### 3×4 快捷浮层实机截图
![Caihong Control Center 3×4 快捷浮层实机截图](docs/images/control-center-overlay.png)

---

## 四、全部 13 个适配驱动清单

| # | 驱动 | 版本 | 上游来源 | 主要功能 |
|---:|---|---|---|---|
| 1 | `Adreno750` | `1.3.5.0` | [SharkyWoA/Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD) + Mesa/DXVK/VKD3D | SM8650 Adreno 750 WDDM 2.7 KMD、DPU10 3K@144Hz、MPO、CIE `L*` 背光、DCVS 限频 |
| 2 | `QcomIris` | `2.6.9.5` | [SharkyWoA/QcomIris](https://github.com/SharkyWoA/QcomIris) | Iris VPU 3.3（H.264 / HEVC / AV1 DXVA 硬件解码与 MFT） |
| 3 | `SM8550Perf` | `2.5.1.0` | [SharkyWoA/SM8550Perf](https://github.com/SharkyWoA/SM8550Perf) | SM8650 4 域 EPSS CPU DVFS 与 15 路 TSENS 温控 |
| 4 | `QcomPower` | `2.6.5.0` | [SharkyWoA/QcomPower](https://github.com/SharkyWoA/QcomPower) + [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) | ADSP PMIC GLINK 电量/功耗、SC8547A 旁路充电、双 KTZ8866 背光、SDAM2 切换邮箱 |
| 5 | `NovatekTouch` | `2.8.6.0` | [SharkyWoA/NovatekTouch](https://github.com/SharkyWoA/NovatekTouch) | NT36532 10 指触控、16384 级压感笔、防误触与息屏 0 Hz |
| 6 | `CaihongPogo` | `1.2.8.0` | 协议参考 [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) | 官方 Tinno 磁吸键盘、PTP 触控板、蓝牙触控板桥接、霍尔唤醒、息屏键盘休眠、原生亮度 OSD 与语音/截图/锁屏键 |
| 7 | `CaihongAudio` | `1.2.9.0` | [SharkyWoA/QcomAudio](https://github.com/SharkyWoA/QcomAudio) + [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) | ADSP AudioReach 6 扬声器（6× AW88261）与双麦采集 |
| 8 | `QcomUsb` | `2.6.5.0` | [SharkyWoA/QcomUsb](https://github.com/SharkyWoA/QcomUsb) | SM8650 DWC31/eUSB2/QMP/WCD9395、闲置 LPM、拓展坞/U 盾防断连、Root Hub 启动保护 |
| 9 | `QcomBt7850` | `2.2.5.1` | [SharkyWoA/QcomWcn7850](https://github.com/SharkyWoA/QcomWcn7850) | WCN7850 Bluetooth 5.3 BTHX 传输驱动（A2DP / HFP） |
| 10 | `QcomSensors` | `3.0.10.0` | [SharkyWoA/QcomSensors](https://github.com/SharkyWoA/QcomSensors) | ADSP SEE SSC 环境光（ALS）、加速度计与陀螺仪 |
| 11 | `QcomCamera` | `5.1.0.0` | [SharkyWoA/QcomCamera](https://github.com/SharkyWoA/QcomCamera) | SM8650 CAMSS 前后双摄（SC1320CS / SC820CS） |
| 12 | `ShengKeys` | `2.3.2.0` | [SharkyWoA/QcomPower](https://github.com/SharkyWoA/QcomPower) | SPMI PDC 物理电源与音量键 |
| 13 | `WinShengGptGuard` | `1.0.0.0` | [SharkyWoA/GptGuard](https://github.com/SharkyWoA/GptGuard) | DiskDrive UpperFilter GPT 写保护过滤器 |

> Wi-Fi 7 使用高通预编译 FastConnect 7800 驱动（不包含在源码树中）。

---

## 五、已知限制与说明

- **无指纹解锁**：一加平板 Pro 硬件本身未配备指纹传感器。
- **不提供电脑端全自动分区刷机脚本**：本项目仅提供平板内驱动更新脚本（`Update-OnTablet.bat` / `install_all.ps1`），全新部署请参考手动步骤文档 [docs/DEPLOY-GUIDE.md](docs/DEPLOY-GUIDE.md)。
- **边缘场景覆盖**：USB-C DP Alt-Mode 外接显示器对不同型号拓展坞的兼容性、前后摄像头自动曝光/白平衡画质、以及整夜息屏待机的长期实测仍在持续完善。

---

## 六、部署说明、平板更新与源码构建

### 1. 全新部署步骤
请完整阅读 [docs/DEPLOY-GUIDE.md](docs/DEPLOY-GUIDE.md)（包含原厂 `boot_a` 与 LUN0 GPT 备份、`sda` 分区划分、DISM 释放 Win11 ARM64、`fastboot boot` 试启、单槽位 `boot_a` 打包以及回退纯安卓的方法）。

### 2. 使用 Release 离线包更新驱动
1. 从 **Releases** 下载 `OnePlusPadPro-WoA-DriverPack-latest.zip` 并解压到平板。
2. 双击 **`Update-OnTablet.bat`**（自动提权运行 `install_all.ps1`，校验 SHA-256、导入测试证书、更新驱动并刷盘；`Adreno750` 默认仅预装不热重载，避免黑屏），完成后正常重启一次即可生效。
3. 如需同时安装控制面板与日常优化脚本，可在管理员 PowerShell 中运行：
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithDailyUx -InstallControlCenter
   ```

### 3. macOS 交叉编译与校验
```bash
python3 scripts/build_all_drivers.py --list
python3 scripts/build_all_drivers.py --only QcomPower,QcomUsb,CaihongPogo
python3 scripts/build_all_drivers.py --verify-only
python3 scripts/pack_release.py && python3 scripts/test_pack_release.py
```

详细硬件拓扑与驱动运维文档见 [docs/CAIHONG-HARDWARE.md](docs/CAIHONG-HARDWARE.md) 与 [docs/CAIHONG-STATUS.md](docs/CAIHONG-STATUS.md)。

---

## 七、许可证与免责声明

- **许可证**：沿用上游 **GNU Affero General Public License v3.0 或更高版本（`AGPL-3.0-or-later`）**，详见 [LICENSE](LICENSE) 与 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
- **分发限制**：**请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发**。
- **免责声明**：本仓库仅含源码、脚本与文档，不含任何微软 Windows ISO、私有签名密钥或原厂分区备份；刷机存在风险，请务必提前备份原始分区。
