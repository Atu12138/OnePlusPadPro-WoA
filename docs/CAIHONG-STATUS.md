# OnePlus Pad Pro (OPD2404 / caihong) WoA 驱动与三系统状态总览

> 设备：OnePlus Pad Pro（`OPD2404` / `caihong`，SM8650，Adreno 750，16 GB + 512 GB）  
> 快照日期：2026-12-31  
> 统一校验：`python3 scripts/build_all_drivers.py --verify-only` → **13/13 PASS**  
> 实时版本查询：`python3 scripts/build_all_drivers.py --list`

---

## 1. 快速总览

- **13 个核心自研 WoA 驱动 + WCN7850 Wi-Fi 7** 全部在实机稳定运行（在线 PnP `261/262 OK` → 本版 `QcomUsb v2.6.5.0` 修复空载 `USB\ROOT_HUB30` Code 43 后达全绿）：PE32+ ARM64 原生头、`.sys`/`.cat` 测试证书签名（`WinCaihongTest2026`）、`.cat` 覆盖与版本号一致性全检通过。
- **单槽位零 GPT 三合一引导（`boot_a`）**：
  - `Sharky Boot Menu` 单槽位三合一镜像（Windows 11 ARM64 + 原生 16 KiB macOS 27 + ColorOS 16 + Fastboot），`AVB0` 重定位至 `0xBFFF000` 并携带完整 `AVBf` Footer，**全程不修改 `sde` GPT 分区表**。
  - **双向零 GPT 一键直切**：全链路采用 **PMK8550 SDAM2（PPID `0x085`, `0x70..0x73`）** 硬件邮箱：
    - Windows 端：`QcomPower v2.6.5.0`（白名单 IOCTL `0x0029A408`）+ `CaihongBootSwitch v2.1.0` + 奥创中心直切按钮；
    - ColorOS 端：`/data/adb/caihong-dualboot/boot-{win11,macos}.sh`（`spmi_sdam7` offset 112）；
    - macOS 端：原生关机/重启直回 ColorOS 或 Sharky Boot Menu。
- **统一 CIE 1931 `L*` 感知线性背光与键盘快捷键**：`Adreno750 v1.3.5.0`、`QcomPower v2.6.5.0` 共用 [CaihongBacklightCurve.h](drivers/QcomPower/src/CaihongBacklightCurve.h)（2.33 nits @ 0% → 600.22 nits @ 100%，每 1% 约 `+0.965 L*`）；`CaihongPogo v1.2.8.0`（HID Consumer `0x006F`/`0x0070` 原生 OSD + 顶排语音 `Win+H` / 截图 `Win+Shift+S` / 锁屏 `Win+L` 快捷键 + 息屏键盘休眠）与 `CaihongControlCenter v3.7.6.0 SE`（WMI 优先读写 + 悬浮菜单快捷截图 + 蓝牙三键适配）实现全端协同。
- **一键离线发布包 & 更新工具**：
  - `python3 scripts/pack_release.py` 输出 `dist/OnePlusPadPro-WoA-DriverPack-latest.zip`（含 13 驱动、17 个日常工具、单槽位三合一打包工具、`install_all.ps1`、`Update-OnTablet.bat`、`MANIFEST.json`、`SHA256SUMS.txt`）。
  - `install_all.ps1` 默认对 `Adreno750` 仅预装（避免热插拔黑屏），并在末尾执行 `Write-VolumeCache -DriveLetter C` 强制刷盘。
  - Mac/Linux 局域网一键更新：`./installer/update_via_lan.sh [平板IP] [safe-all|status|verify|驱动名]`。

---

## 2. 13 个核心 WoA 驱动实机状态（2026-12-31）

| # | 驱动 | 当前版本 | DriverVer | 硬件 ID | 构建脚本 | 关键特性与实机状态 |
|---:|---|---|---|---|---|---|
| 1 | **SM8550Perf** | **2.5.1.0** | 12/31/2026 | `ACPI\CAIH0001` | `build_drivers.py` | SM8650 4 域 EPSS DVFS + 15 路 TSENS 热控 + 省电/均衡/性能三档功耗限频（联动 GPU OPP 上限） |
| 2 | **ShengKeys** | **2.3.2.0** | 12/29/2026 | `ACPI\CAIH0002` | `build_drivers.py` | SPMI PDC 物理电源/音量键 HID，实机稳定 |
| 3 | **QcomPower** | **2.6.5.0** | 12/31/2026 | `ACPI\CAIH0003` | `build_drivers.py` | ADSP PMIC GLINK 9510mAh 电池/功耗遥测 + SC8547A 旁路直供电（`IOCTL_SHENG_CHARGE_MODE`）+ 零 GPT SDAM2 三系统邮箱 + CIE `L*` 双 KTZ8866 背光 |
| 4 | **CaihongPogo** | **1.2.8.0** | 01/01/2027 | `ACPI\CAIH0004`, `ROOT\CAIHPOGO` | `build_drivers.py` | 官方磁吸键盘 + 认证 PTP 精密触控板 + 脱机蓝牙 PTP 桥接 + 霍尔合盖防抖 + 息屏键盘休眠 + HID 原生亮度 OSD + 语音/截图/锁屏快捷键 |
| 5 | **CaihongAudio** | **1.2.9.0** | 12/31/2026 | `ACPI\CAIH0005`, `ROOT\CAIHAUD` | `build_audio.py` | ADSP AudioReach 6× AW88261 扬声器 + 双麦采集 + 横竖屏声道跟随 |
| 6 | **QcomUsb** | **2.6.5.0** | 12/31/2026 | `ACPI\CAIH0006` | `build_drivers.py` | SM8650 USB-C Host / eUSB2 / QMP / WCD9395 + U 盾/Hub 兼容 + S0ix 0Hz + **Root Hub 启动保护 & 空口禁 WPR**（根治空载 `USB\ROOT_HUB30` Code 43） |
| 7 | **QcomBt7850** | **2.2.5.1** | 12/30/2026 | `ACPI\CAIH0007`, `ACPI\QCOM85B0`, `ROOT\CAIHBT` | `build_drivers.py` | WCN7850 Bluetooth 5.3 BTHX 传输过滤器 + LPE 0Hz 待机 |
| 8 | **NovatekTouch** | **2.8.6.0** | 12/31/2026 | `ACPI\NVTK3653` | `build_drivers.py` | NT36532 3000×2120 10 指触控 + 16384 级压感笔 + 防误触 + 0Hz 待机 |
| 9 | **WinShengGptGuard** | **1.0.0.0** | 12/10/2026 | DiskDrive UpperFilter | `build_drivers.py` | 内核级 GPT 写保护过滤器（位于 `partmgr` 之前） |
| 10 | **QcomSensors** | **3.0.10.0** | 12/30/2026 | `ACPI\CAIH0008`, `ROOT\QcomSensors` | `build_sensors.py` | ADSP SEE SSC + FastRPC：环境光 ALS + 3D 加速度计 + 3D 陀螺仪 |
| 11 | **QcomCamera** | **5.1.0.0** | 12/30/2026 | `ACPI\CAIH0009`, `ROOT\QcomCamera` | `build_camera.py` | SM8650 CAMSS/CCI v2：SC1320CS 后摄 + SC820CS 前摄 |
| 12 | **QcomIris** | **2.6.9.5** | 12/30/2026 | `ACPI\CAIH000A`, `ROOT\QcomIris` | `build_iris.py` | Iris VPU 3.3 硬件视频编解码（H.264 / HEVC / AV1 DXVA + ZC 零拷贝 4K60） |
| 13 | **Adreno750** | **1.3.5.0** | 12/31/2026 | `ACPI\QCOM0750` | `build_gpu.py` | Adreno 750 WDDM 2.7 KMD + DPU10 3000×2120@144Hz + MPO + 18 UMD（D3D11/12/Vulkan/OGL/OCL ARM64+x86）+ 性能档位 DCVS 限频 + CIE `L*` 背光查表 |

> 外部预编译包：`dist/drivers/QcomWcn7850Wifi/`（Qualcomm FastConnect 7800 Wi-Fi 7 `1.0.4458.2600`），实机稳定在线。

---

## 3. 日常体验套件与常用命令

### 3.1 平板本地一键更新
解压 `OnePlusPadPro-WoA-DriverPack-latest.zip` 后，双击 **`Update-OnTablet.bat`**（自动请求管理员权限并调用 `install_all.ps1`），或手动运行：

```powershell
powershell -ExecutionPolicy Bypass -File .\install_all.ps1                 # 安全全量更新（Adreno750 仅预装防黑屏 + 刷盘）
powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithDailyUx    # 附带应用日常优化（Edge 4K60、音频方向、自适应亮度、Modern Standby 等）
powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -InstallControlCenter  # 编译安装奥创中心 v3.7.6.0 SE
```

### 3.2 Mac / Linux 开发机命令
```bash
# 查看/校验全部 13 驱动
python3 scripts/build_all_drivers.py --list
python3 scripts/build_all_drivers.py --verify-only

# 选择性构建 + 签名 + 校验
python3 scripts/build_all_drivers.py --only QcomPower,QcomUsb,CaihongPogo

# 重新生成离线发布包并跑 14 项完整性测试
python3 scripts/pack_release.py && python3 scripts/test_pack_release.py

# 局域网一键更新到平板
./installer/update_via_lan.sh 192.168.31.8 safe-all
```

### 3.3 Modern Standby（S0ix）调优说明
- DSDT 沿用与 `SharkyWoA-sheng` 一致的稳定结构：保留 `CPU0..7` 静态 `_LPI`（PSCI `C1/C4`），不声明第三方 `PEP0 (QCOM0C17)` 以避免误关 QUP/PCIe/GLink 时钟。
- 运行 `tools\DailyPolish\OptimizeModernStandby.ps1 -Apply` 可关闭电池待机联网（Disconnected Standby）、禁用 WoWLAN / 唤醒定时器 / 自动维护唤醒并设置合理自动睡眠时间，显著压低息屏待机功耗；配合 `QcomUsb v2.6.5.0` 确保空载 USB PHY 稳定进入 Idle LPM。
