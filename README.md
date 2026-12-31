# OnePlusPadPro-WoA — 一加平板 Pro (OPD2404 / SM8650) Windows 11 ARM64 社区移植项目

> [!IMPORTANT]
> **非官方社区移植声明**：本项目（`OnePlusPadPro-WoA`）为面向一加平板 Pro（`OPD2404` / `caihong` / `SM8650`）的独立社区移植衍生项目，**并非 SharkyWoA 官方仓库**，与上游作者无官方隶属关系。本项目核心 Windows 驱动栈、UEFI 引导架构与 OPD2404 硬件 bring-up 移植/受益自 **[SharkyWoA-sheng](https://github.com/SharkyWoA/SharkyWoA-sheng)**、**[UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong)** 与 **[Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)**，严格遵循上游 **`AGPL-3.0-or-later`** 开源协议并向所有上游贡献者致谢。

> **设备**：一加平板 Pro（国行 `OPD2404` / `OP5D77L1` / `caihong`，高通骁龙 8 Gen 3 `SM8650` + Adreno 750）  
> **实机状态**：整体完成度约 **95%（主力日常可用）** · 设备管理器 **262 / 262 全绿（0 报错）**  
> **移植与新增亮点**：13 个适配 SM8650 的签名驱动 + 奥创控制中心 SE + **全栈「一键网银模式」** + CIE 1931 `L*` 光学标定背光 + 官方键盘脱机蓝牙触控板桥接 + **单槽位零 GPT 三系统直切（Win11 / 原生 macOS 27 / ColorOS 16）**

---

## 一、诚挚致谢上游开源项目（驱动与架构来源）

本项目的绝大部分 Windows 内核/用户态驱动框架、UEFI 框架与 OPD2404 底层硬件知识均来自以下杰出的开源上游项目，特此完整标注与致谢：

1. **[SharkyWoA](https://github.com/SharkyWoA)（[SharkyWoA-sheng](https://github.com/SharkyWoA/SharkyWoA-sheng)，`AGPL-3.0-or-later`）** — 本项目核心驱动栈与 UEFI 架构直接移植自 `SharkyWoA` 开源组件：
   - **UEFI 与基础框架**：[UEFI-sheng](https://github.com/SharkyWoA/UEFI-sheng)、[SM8550Kit](https://github.com/SharkyWoA/SM8550Kit)
   - **GPU 与图形栈**：[Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD)、[Adreno740-UMD-Mesa](https://github.com/SharkyWoA/Adreno740-UMD-Mesa)、[Adreno740-D3D11-DXVK](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK)、[Adreno740-D3D12-VKD3D](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D)
   - **核心内核驱动**：[QcomPower](https://github.com/SharkyWoA/QcomPower)、[SM8550Perf](https://github.com/SharkyWoA/SM8550Perf)、[QcomAudio](https://github.com/SharkyWoA/QcomAudio)、[QcomIris](https://github.com/SharkyWoA/QcomIris)、[QcomCamera](https://github.com/SharkyWoA/QcomCamera)、[QcomSensors](https://github.com/SharkyWoA/QcomSensors)、[QcomUsb](https://github.com/SharkyWoA/QcomUsb)、[QcomWcn7850](https://github.com/SharkyWoA/QcomWcn7850)、[NovatekTouch](https://github.com/SharkyWoA/NovatekTouch)、[GptGuard](https://github.com/SharkyWoA/GptGuard)
2. **[UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong)** — 致谢一加平板 Pro（`OPD2404` / `SM8650`）真机硬件 bring-up 先驱：
   - 提供了 OPD2404 内存映射/硬件拓扑、双 KTZ8866 背光寄存器与 CSOT-NT36532 原厂光学亮度曲线、6× AW88261 音频功放配置、一加官方 Tinno 磁吸键盘单线 UART 协议，以及单槽位三系统中原生 16 KiB macOS 27（`DarwinBootPkg` / `UniXNUPkg`）引导接口。
3. **[Project-Silicium/Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)**（`LanaiPkg` / SM8650）与 **Microsoft Project Mu / EDK2** — 提供 SM8650 平台基础 UEFI/ACPI 构建底座。

> 本仓库严格遵循上游 `SharkyWoA-sheng` 的 **`AGPL-3.0-or-later`** 开源协议；本项目所做工作为 **SM8550 → SM8650（OPD2404）硬件移植、实机排障修复，以及面向日常办公的特色功能扩展**。

---

## 二、重磅特色功能：全栈「一键网银模式」

在国内把 ARM64 Windows 平板当主力办公/财务本，最大的痛点就是**银行实体 USBKey（U 盾 / K 宝）在拓展坞下频繁掉线、休眠后无法识别，以及新版 Edge 打开传统网银控件兼容性配置繁琐**。

本项目在一加平板 Pro 上游 `QcomUsb` 基础上深度加固，打造了从**内核 USB 驱动 → 系统浏览器策略 → 控制中心交互**全栈贯通的 **「一键网银模式」**：

1. **内核 USB 层防掉线（`QcomUsb v2.6.5.0`，基于 [SharkyWoA/QcomUsb](https://github.com/SharkyWoA/QcomUsb) 移植增强）**：
   - 修复 SM8650 DWC31 的 `GFLADJ` 30 MHz UTMI 帧时钟漂移与 `GUCTL1/GUCTL3` 扩展坞 Transaction Translator（TT Split）事务调度，确保通过 Type-C 拓展坞转接的 **USB 1.1 / 2.0 低速/全速 HID 类 U 盾（如农行 K 宝、工行 U 盾、邮储 U-Key）** 稳定枚举与通讯。
   - **硬件 LPM 强保护**：一旦检测到任意 Hub / USB 2.0 设备 / U 盾在线，严格锁定禁止 `GUSB2PHYCFG.SUSPHY / ENBLSLPM` 进入 U2/L1 休眠；支持 S0ix 息屏唤醒后 **2000 ms 宽限期** 并跳过破坏性 SuperSpeed 暖复位，避免唤醒即掉 U 盾。
   - **空载 Root Hub 启动防冲突**：开机 `USBHUB3` 初始化阶段严格延后 QMP 方向切换与空口暖复位，彻底根治设备管理器 `USB\ROOT_HUB30` Code 43 感叹号。
2. **系统与浏览器兼容层（`OptimizeBankEBank.ps1`）**：
   - 一键启用 Microsoft Edge **IE 兼容模式策略**、主流银行网银信任站点与 ActiveX / 密码控件兼容环境，支持完整备份与一键还原。
3. **控制中心一键启停与实时自检（`CaihongControlCenter SE`）**：
   - 主面板底部提供醒目全宽 **「一键网银模式」** 卡片，3×4 快捷浮层同步内置磁贴；点击即可自动校验管理员权限、下发 Edge IE 兼容策略并实时回显就绪徽章。

---

## 三、奥创控制中心（CaihongControlCenter SE v3.7.6.0）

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
  - 优先读写 Windows WMI 亮度接口，拖动控制中心滑块、拖动 Windows 快捷栏原生亮度条、或按官方键盘 F1/F2 亮度键（弹出系统原生 OSD）**三端 100% 同步**，全部运行在同一条基于原厂屏幕光学曲线标定的 `2.33 → 600.2 nits` 感知线性曲线上。
- **3×4 可自定义快捷浮层**：
  - 支持 `Ctrl+Alt+Space` 快捷键或托盘一键呼出，右上角小铅笔图标随时自定义 12 枚高频磁贴顺序（含一键网银模式、性能档位、智能充电、刷新率、护眼色温、自动旋转、蓝牙触控板、6 扬声器声道跟随、一键回 ColorOS、一键切 macOS 等）。
- **官方磁吸键盘脱机蓝牙精密触控板无缝桥接（`CaihongBleHandoff`）**：
  - 键盘吸附走 Pogo 触点直连；**拔下键盘切蓝牙模式后自动把蓝牙触控板原始帧注入 `CaihongPogo` 认证 Windows 11 PTP 管线**，无线状态下照样享受原生多指精密手势。
- **单槽位零 GPT 三系统一键安全直切**：
  - 一键重启回 ColorOS 16 / 一键重启切原生 macOS 27，底层调用 `CaihongBootSwitch v2.1.0` 写 PMK8550 硬件邮箱，**绝不碰任何分区表**。

---

## 四、已适配的 13 个核心驱动 + Wi-Fi 7 完整清单（含上游来源）

全部 13 个核心驱动通过 PE32+ ARM64 头校验、Authenticode 测试签名、`.cat` 覆盖率及版本号一致性全检（`python3 scripts/build_all_drivers.py --verify-only` → **13/13 PASS**）：

| # | 驱动名称 | 当前版本 | 上游来源 | OPD2404 适配与新增功能 |
|---:|---|---|---|---|
| 1 | **Adreno750** | `1.3.5.0` | [SharkyWoA/Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD) + Mesa/DXVK/VKD3D | 移植至 SM8650 Adreno 750 + DPU10，支持 **3000×2120 @ 144 Hz**、18 个 ARM64/WOW64 UMD（D3D11/12/Vulkan/OGL/OCL）、MPO、性能档位 DCVS OPP 限频、**CIE 1931 `L*` 感知线性背光查表** |
| 2 | **QcomIris** | `2.6.9.5` | [SharkyWoA/QcomIris](https://github.com/SharkyWoA/QcomIris) | SM8650 Iris VPU 3.3 硬件视频解码（H.264 / HEVC / **AV1 4K60 DXVA 零拷贝解码**） |
| 3 | **SM8550Perf** | `2.5.1.0` | [SharkyWoA/SM8550Perf](https://github.com/SharkyWoA/SM8550Perf) | 移植至 SM8650 2+3+2+1 四域 EPSS DVFS + 15 路 TSENS 温控 + 省电/均衡/性能三档功耗墙 |
| 4 | **QcomPower** | `2.6.5.0` | [SharkyWoA/QcomPower](https://github.com/SharkyWoA/QcomPower) + [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) | ADSP 拉起、9510 mAh PMIC GLINK 电量功耗遥测、SC8547A 旁路智能充电、双 KTZ8866 CIE `L*` 背光、**PMK8550 SDAM2 零 GPT 三系统切换硬件邮箱** |
| 5 | **NovatekTouch** | `2.8.6.0` | [SharkyWoA/NovatekTouch](https://github.com/SharkyWoA/NovatekTouch) | 适配 OPD2404 NT36532 SPI：3000×2120 10 指触控 + **16384 级压感手写笔** + 霍尔合盖防误触 + S0ix 0 Hz |
| 6 | **CaihongPogo** | `1.2.6.0` | 协议参考 [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong)（OPD2404 Tinno 键盘独立适配） | 一加官方磁吸键盘 + Windows 11 认证 PTP 精密触控板 + 脱机蓝牙 PTP 注入接口 + 打字防误触 + 霍尔合盖防抖唤醒 + **HID Consumer 原生亮度 OSD** |
| 7 | **CaihongAudio** | `1.2.9.0` | [SharkyWoA/QcomAudio](https://github.com/SharkyWoA/QcomAudio) + [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) | 适配 OPD2404 ADSP AudioReach TDM **6 扬声器 (`6× AW88261`)** + 双麦采集 + 横竖屏声道随屏自动旋转 |
| 8 | **QcomUsb** | `2.6.5.0` | [SharkyWoA/QcomUsb](https://github.com/SharkyWoA/QcomUsb) | 移植至 SM8650 DWC31/eUSB2/QMP/WCD9395，新增 **网银 U 盾 & 拓展坞 TT Split / LPM 保护**、S0ix 2000ms 免断连恢复、**空载 Root Hub 初始化保护（零 Code 43）** |
| 9 | **QcomBt7850** | `2.2.5.1` | [SharkyWoA/QcomWcn7850](https://github.com/SharkyWoA/QcomWcn7850) | Qualcomm WCN7850 Bluetooth 5.3 BTHX 传输驱动（A2DP / HFP 蓝牙通话 + S0ix 0 Hz） |
| 10 | **QcomSensors** | `3.0.10.0` | [SharkyWoA/QcomSensors](https://github.com/SharkyWoA/QcomSensors) | ADSP SEE SSC + FastRPC 传感器中枢：环境光（ALS）+ 3D 加速度计 + 3D 陀螺仪（自动旋转） |
| 11 | **QcomCamera** | `5.1.0.0` | [SharkyWoA/QcomCamera](https://github.com/SharkyWoA/QcomCamera) | 适配 SM8650 CAMSS/CCI v2 前后双摄（SC1320CS 后摄 + SC820CS 前摄） |
| 12 | **ShengKeys** | `2.3.2.0` | [SharkyWoA/QcomPower](https://github.com/SharkyWoA/QcomPower) | SPMI PDC 物理电源键 / 音量键 HID 与休眠唤醒 |
| 13 | **WinShengGptGuard** | `1.0.0.0` | [SharkyWoA/GptGuard](https://github.com/SharkyWoA/GptGuard) | 内核级 DiskDrive UpperFilter GPT 写保护过滤器（防跨区破坏安卓/macOS 分区） |
| 外部 | **FastConnect 7800** | `1.0.4458.2600` | 高通预编译驱动 | WCN7850 Wi-Fi 7 无线网卡驱动 |

---

## 五、单槽位零 GPT 三系统体系与 Modern Standby 调优

### 1. 单槽位零 GPT 三合一引导（`boot_a`）
- **告别改分区表变砖风险**：基于 [SharkyWoA/UEFI-sheng](https://github.com/SharkyWoA/UEFI-sheng) 引导框架与 [UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) DarwinBootPkg，将 **Sharky Boot Menu** 集成进单个 `boot_a` 镜像（重定位 AVB2 `AVB0` 至 `0xBFFF000` 并携带合规 `AVBf` Footer），开机直接提供 4 选 1 图形菜单：**Windows 11 ARM64 / 原生 16 KiB macOS 27 / ColorOS 16 / Fastboot**。
- **双向硬件邮箱一键直切**：Windows（`QcomPower` + `CaihongBootSwitch v2.1.0`）与 ColorOS（`/data/adb/caihong-dualboot/boot-{win11,macos}.sh`）统一通过 **PMK8550 SDAM2（PPID `0x085`, `0x70..0x73`）** 写入单次直启魔数（`"SHKY"` / `"SHKM"`），重启直进目标系统，**全程 0 字节写入 GPT 分区表**。
- 详见 [uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md](uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md)。

### 2. Modern Standby（S0ix）与 17 个日常体验套件
- 内置 `OptimizeModernStandby.ps1`：启用电池息屏断网（Disconnected Standby）、禁用 WCN7850 WoWLAN / 唤醒定时器 / 自动维护唤醒，配合全栈驱动 LPE 0 Hz 与 CPU0..7 PSCI `_LPI` 显著压低息屏待机掉电。
- 同时配套 `OptimizeEdge4K60.ps1`（Edge 4K60 硬解优化）、`Configure4K60Players.ps1`、`CaihongAudioOrientation.ps1`（声道随屏旋转）、`ConfigureAdaptiveBrightness.ps1`、`OptimizeTabletSystem.ps1`、`OptimizeWin11TabletDebloat.ps1`、`VerifyWoAAcceptance.ps1` 等 17 个开箱即用工具。

---

## 六、快速安装指南（推荐直接下载 Release 整包）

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

## 七、从源码构建（macOS Apple Silicon 原生交叉编译）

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

## 八、开源协议与免责声明

- **开源协议**：严格沿用上游 `SharkyWoA-sheng` 的 **GNU Affero General Public License v3.0 或更高版本（`AGPL-3.0-or-later`）**，详见 [LICENSE](LICENSE)。
- **免责声明**：本仓库仅包含源码、构建脚本与公开文档，**不包含任何微软 Windows ISO、私有签名密钥或原厂分区备份**；刷机前请务必备份原始分区镜像。
