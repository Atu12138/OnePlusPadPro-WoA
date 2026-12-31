# SharkyWoA-caihong — 一加平板 Pro (OPD2404 / SM8650) Windows 11 ARM64 全栈开源项目

> **设备**：一加平板 Pro（国行 `OPD2404` / `OP5D77L1` / `caihong`，高通骁龙 8 Gen 3 `SM8650` + Adreno 750）  
> **实机完成度**：约 **95%（主力日常可用）** · 设备管理器 **262 / 262 全绿（0 报错）**  
> **特色亮点**：13 个全自研 ARM64 内核驱动 + 奥创控制中心 SE + **全栈「一键网银模式」** + **单槽位零 GPT 三系统直切（Win11 / 原生 macOS 27 / ColorOS 16）**

本项目深受 [SharkyWoA-sheng](https://github.com/SharkyWoA/SharkyWoA-sheng) 模块化架构与 [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) 的 OPD2404 硬件 bring-up 启发，在此致谢。

---

## 一、重磅特色功能：全栈「一键网银模式」

在国内把 ARM64 Windows 平板当主力办公/财务本，最大的痛点就是**银行实体 USBKey（U 盾 / K 宝）在拓展坞下频繁掉线、休眠后无法识别，以及新版 Edge 打开传统网银控件兼容性配置繁琐**。

本项目专门为国内网银办公场景打造了从**内核 USB 驱动 → 系统浏览器策略 → 控制中心交互**全栈贯通的 **「一键网银模式」**：

1. **内核 USB 层防掉线（`QcomUsb v2.6.5.0`）**：
   - 修复 SM8650 DWC31 的 `GFLADJ` 30 MHz UTMI 帧时钟漂移与 `GUCTL1/GUCTL3` 扩展坞 Transaction Translator（TT Split）事务调度，确保通过 Type-C 拓展坞转接的 **USB 1.1 / 2.0 低速/全速 HID 类 U 盾（如农行 K 宝、工行 U 盾、邮储 U-Key）** 稳定枚举与通讯。
   - **硬件 LPM 强保护**：一旦检测到任意 Hub / USB 2.0 设备 / U 盾在线，严格锁定禁止 `GUSB2PHYCFG.SUSPHY / ENBLSLPM` 进入 U2/L1 休眠；支持 S0ix 息屏唤醒后 **2000 ms 宽限期** 并跳过破坏性 SuperSpeed 暖复位，避免唤醒即掉 U 盾。
   - **空载 Root Hub 启动防冲突**：开机 `USBHUB3` 初始化阶段严格延后 QMP 方向切换与空口暖复位，彻底根治设备管理器 `USB\ROOT_HUB30` Code 43 感叹号。
2. **系统与浏览器兼容层（`OptimizeBankEBank.ps1`）**：
   - 一键启用 Microsoft Edge **IE 兼容模式策略**、主流银行网银信任站点与 ActiveX / 密码控件兼容环境，支持完整备份与一键还原。
3. **控制中心一键启停与实时自检（`CaihongControlCenter SE`）**：
   - 主面板底部提供醒目全宽 **「一键网银模式」** 卡片，3×4 快捷浮层同步内置磁贴；点击即可自动校验管理员权限、下发 Edge IE 兼容策略并实时回显就绪徽章。

---

## 二、奥创控制中心（CaihongControlCenter SE v3.7.6.0）

专为平板触控与键鼠双场景打造的原生 C# 轻量控制中心（低内存占用、暗夜 ROG 红钢刃风格），全面整合性能、功耗、显示、外设、网银模式与三系统切换：

### 1. 主面板仪表盘示例图（总览 + 实时功耗限频条 + 一键网银模式大卡片）
![Caihong Control Center SE 主面板示例图](docs/images/control-center-dashboard.png)

### 2. 3×4 自定义快捷浮层 & 全栈「一键网银模式」架构示例图
![3×4 快捷控制浮层与一键网银模式示例图](docs/images/control-center-overlay-ebank.png)

### 控制中心已实现的全部功能
- **三档性能与温控模式（联动 CPU + GPU 硬件限频）**：
  - `省电续航`（X4 ≤ 1.80 GHz / GPU ≤ 500 MHz）、`智能均衡`（X4 ≤ 2.80 GHz / GPU ≤ 720 MHz）、`狂暴性能`（X4 ≤ 3.30 GHz / GPU ≤ 903 MHz），界面下方实时展示**整机功耗（电池/USB 分项 W 数）、当前 CPU/GPU 频率上限与 SoC 温度**。
- **智能充电保护（硬件旁路直供电）**：
  - 通过 `QcomPower` 专有 `IOCTL_SHENG_CHARGE_MODE` 下发 `SC8547A` 硬件旁路指令并实时回读硬件状态，插电办公保护 9510 mAh 电池不鼓包、不虚报。
- **三端统一的 CIE 1931 `L*` 亮度与护眼色温**：
  - 优先读写 Windows WMI 亮度接口，拖动控制中心滑块、拖动 Windows 快捷栏原生亮度条、或按官方键盘 F1/F2 亮度键（弹出系统原生 OSD）**三端 100% 同步**，全部运行在同一条光学标定的 `2.33 → 600.2 nits` 感知线性曲线上。
- **3×4 可自定义快捷浮层**：
  - 支持 `Ctrl+Alt+Space` 快捷键或托盘一键呼出，右上角小铅笔图标随时自定义 12 枚高频磁贴顺序（含一键网银模式、性能档位、智能充电、刷新率、护眼色温、自动旋转、蓝牙触控板、6 扬声器声道跟随、一键回 ColorOS、一键切 macOS 等）。
- **官方磁吸键盘脱机蓝牙精密触控板无缝桥接（`CaihongBleHandoff`）**：
  - 键盘吸附走 Pogo 触点直连；**拔下键盘切蓝牙模式后自动把蓝牙触控板原始帧注入 `CaihongPogo` 认证 Windows 11 PTP 管线**，无线状态下照样享受原生多指精密手势。
- **单槽位零 GPT 三系统一键安全直切**：
  - 一键重启回 ColorOS 16 / 一键重启切原生 macOS 27，底层调用 `CaihongBootSwitch v2.1.0` 写 PMK8550 硬件邮箱，**绝不碰任何分区表**。

---

## 三、已实现的 13 个核心自研驱动 + Wi-Fi 7 全栈清单

全部 13 个核心驱动通过 PE32+ ARM64 头校验、Authenticode 测试签名、`.cat` 覆盖率及版本号一致性全检（`python3 scripts/build_all_drivers.py --verify-only` → **13/13 PASS**）：

| # | 驱动名称 | 最新版本 | 硬件 ID / 芯片 | 已实现的核心功能 |
|---:|---|---|---|---|
| 1 | **Adreno750** | `1.3.5.0` | `ACPI\QCOM0750` (Adreno 750 + DPU10) | WDDM 2.7 KMD + 18 个 ARM64/WOW64 UMD（D3D11/D3D12/Vulkan/OpenGL/OpenCL）、**3000×2120 @ 144 Hz**、MPO 硬件合成、性能档位 DCVS OPP 限频、**CIE 1931 `L*` 感知线性背光查表**、DP 外接显示管线 |
| 2 | **QcomIris** | `2.6.9.5` | `ACPI\CAIH000A`, `ROOT\QcomIris` (Iris VPU 3.3) | H.264 / HEVC / **AV1 4K60 DXVA 硬件零拷贝（Zero-Copy）视频解码**与 MFT |
| 3 | **SM8550Perf** | `2.5.1.0` | `ACPI\CAIH0001` (SM8650 EPSS + TSENS) | 2+3+2+1 四域 CPU DVFS 调频、15 路 TSENS 温控、省电/均衡/性能三档功耗策略、睡眠快照 |
| 4 | **QcomPower** | `2.6.5.0` | `ACPI\CAIH0003` (ADSP PMIC GLINK + SC8547A + 双 KTZ8866) | ADSP 拉起、9510 mAh 双电量计/充放电功耗遥测、硬件旁路智能充电、双 KTZ8866 CIE `L*` 背光、**PMK8550 SDAM2 零 GPT 三系统切换硬件邮箱**、传感器/DP Alt-Mode 桥接 |
| 5 | **NovatekTouch** | `2.8.6.0` | `ACPI\NVTK3653` (NT36532 SPI) | 3000×2120 10 指高响应触控、**16384 级压感手写笔**、霍尔合盖防误触、S0ix 息屏 0 Hz 降耗 |
| 6 | **CaihongPogo** | `1.2.6.0` | `ACPI\CAIH0004`, `ROOT\CAIHPOGO` (Tinno UART) | 官方磁吸键盘 + Windows 11 认证 PTP 精密触控板 + 脱机蓝牙 PTP 注入接口 + 打字防掌误触 + 霍尔合盖防抖唤醒 + **HID Consumer 原生亮度 OSD（无双写冲突）** |
| 7 | **CaihongAudio** | `1.2.9.0` | `ACPI\CAIH0005`, `ROOT\CAIHAUD` (6× AW88261 + WCD9395) | ADSP AudioReach TDM **6 扬声器立体声外放** + 双麦克风采集 + 横竖屏声道随屏自动旋转 |
| 8 | **QcomUsb** | `2.6.5.0` | `ACPI\CAIH0006` (DWC31 / eUSB2 / QMP / WCD9395) | USB-C 3.2 Host/OTG 正反插、**网银 U 盾 & Type-C 拓展坞 TT Split / LPM 保护**、S0ix 2000ms 免断连恢复、**空载 Root Hub 初始化保护（零 Code 43）**、闲置 PHY LPM 省电 |
| 9 | **QcomBt7850** | `2.2.5.1` | `ACPI\CAIH0007`, `ACPI\QCOM85B0`, `ROOT\CAIHBT` | Qualcomm WCN7850 Bluetooth 5.3 BTHX 传输驱动（支持 A2DP / HFP 蓝牙通话 + S0ix 0 Hz） |
| 10 | **QcomSensors** | `3.0.10.0` | `ACPI\CAIH0008`, `ROOT\QcomSensors` | ADSP SEE SSC + FastRPC 传感器中枢：环境光（ALS）+ 3D 加速度计 + 3D 陀螺仪（自动旋转） |
| 11 | **QcomCamera** | `5.1.0.0` | `ACPI\CAIH0009`, `ROOT\QcomCamera` | SM8650 CAMSS/CCI v2 前后双摄驱动（SC1320CS 后摄 + SC820CS 前摄） |
| 12 | **ShengKeys** | `2.3.2.0` | `ACPI\CAIH0002` (SPMI PDC) | 物理电源键 / 音量键 HID 与休眠唤醒支持 |
| 13 | **WinShengGptGuard** | `1.0.0.0` | DiskDrive UpperFilter | 内核级磁盘分区保护器（置于 `partmgr` 之前，防止误写跨区破坏安卓/macOS 分区） |
| 外部 | **FastConnect 7800** | `1.0.4458.2600` | `PCI\VEN_17CB&DEV_1107` (WCN7850) | Wi-Fi 7 无线网卡驱动（预编译外部包） |

---

## 四、单槽位零 GPT 三系统体系与 Modern Standby 调优

### 1. 单槽位零 GPT 三合一引导（`boot_a`）
- **告别改分区表变砖风险**：传统改 `sde` GPT 切槽方案极易在异常断电或脚本中断后触发 Fastboot 锁死；本方案将 **Sharky Boot Menu** 集成进单个 `boot_a` 镜像（重定位 AVB2 `AVB0` 至 `0xBFFF000` 并携带合规 `AVBf` Footer），开机直接提供 4 选 1 图形菜单：**Windows 11 ARM64 / 原生 16 KiB macOS 27 / ColorOS 16 / Fastboot**。
- **双向硬件邮箱一键直切**：Windows（`QcomPower` + `CaihongBootSwitch v2.1.0`）与 ColorOS（`/data/adb/caihong-dualboot/boot-{win11,macos}.sh`）统一通过 **PMK8550 SDAM2（PPID `0x085`, `0x70..0x73`）** 写入单次直启魔数（`"SHKY"` / `"SHKM"`），重启直进目标系统，**全程 0 字节写入 GPT 分区表**。
- 详见 [uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md](uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md)。

### 2. Modern Standby（S0ix）与 17 个日常体验套件
- 内置 `OptimizeModernStandby.ps1`：启用电池息屏断网（Disconnected Standby）、禁用 WCN7850 WoWLAN / 唤醒定时器 / 自动维护唤醒，配合全栈驱动 LPE 0 Hz 与 CPU0..7 PSCI `_LPI` 显著压低息屏待机掉电。
- 同时配套 `OptimizeEdge4K60.ps1`（Edge 4K60 硬解优化）、`Configure4K60Players.ps1`、`CaihongAudioOrientation.ps1`（声道随屏旋转）、`ConfigureAdaptiveBrightness.ps1`、`OptimizeTabletSystem.ps1`、`OptimizeWin11TabletDebloat.ps1`、`VerifyWoAAcceptance.ps1` 等 17 个开箱即用工具。

---

## 五、快速安装指南（推荐直接下载 Release 整包）

1. 前往本仓库右侧 **Releases** 下载 `OnePlusPadPro-WoA-DriverPack-latest.zip` 并解压到平板任意目录。
2. 直接双击 **`Update-OnTablet.bat`**（自动请求管理员权限并调用 `install_all.ps1`）：
   - 自动校验全部 93 个文件的 `SHA256SUMS.txt`；
   - 自动导入测试证书 `wincaihong_test.cer`；
   - 按依赖顺序安全安装驱动（**`Adreno750` 默认仅预装不热重载，杜绝更新时黑屏**）；
   - 安装结束自动执行 `Write-VolumeCache -DriveLetter C` 强制刷盘，避免重启丢文件。
3. 如需同时安装奥创控制中心与日常体验优化，在管理员 PowerShell 中运行：
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithDailyUx -InstallControlCenter
   ```
4. 安装完成后正常重启一次平板即可全部生效。

---

## 六、从源码构建（macOS Apple Silicon 原生交叉编译）

```bash
# 1. 查看 13 个核心驱动版本与硬件 ID 清单
python3 scripts/build_all_drivers.py --list

# 2. 按需编译 + 签名 + 校验（如 QcomPower / QcomUsb / CaihongPogo）
python3 scripts/build_all_drivers.py --only QcomPower,QcomUsb,CaihongPogo
python3 scripts/build_all_drivers.py --verify-only

# 3. 打包一键离线驱动整包并运行 14 项打包完整性单测
python3 scripts/pack_release.py && python3 scripts/test_pack_release.py

# 4. Mac/Linux 局域网一键推送更新到平板
./installer/update_via_lan.sh 192.168.31.8 safe-all
```

更多硬件地址与驱动详情请查阅：
- [docs/CAIHONG-HARDWARE.md](docs/CAIHONG-HARDWARE.md)（OPD2404 真机硬件拓扑与内存/外设基址档案）
- [docs/CAIHONG-STATUS.md](docs/CAIHONG-STATUS.md)（13 驱动版本状态与运维命令手册）

---

## 七、致谢与开源协议

- 致谢项目：[SharkyWoA/SharkyWoA-sheng](https://github.com/SharkyWoA/SharkyWoA-sheng)、[UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong)、[Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)。
- 开源协议：遵循 **GNU Affero General Public License v3.0 或更高版本（`AGPL-3.0-or-later`）**，详见 [LICENSE](LICENSE)。
- 免责声明：本仓库仅包含源码、构建脚本与公开文档，**不包含任何微软 Windows ISO、私有签名密钥或原厂分区备份**；刷机前请务必备份原始分区镜像。
