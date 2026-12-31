#!/usr/bin/env python3
"""
pack_release.py - OnePlus Pad Pro (OPD2404 / caihong, SM8650) WoA 离线驱动包一键打包工具.

Python 3 标准库实现，收集 dist/drivers/ 下全部 13 个核心驱动、测试证书
dist/cert/wincaihong_test.cer、dist/UEFI-caihong.img / dist/UEFI-caihong-s0ix-test.img
以及 tools/ 下 16 个日常体验工具（见 REQUIRED_TOOL_FILES，包含 CaihongControlCenter
全部 4 个文件、CaihongBootSwitch.cs、OptimizeWin11TabletDebloat.ps1、
Configure4K60Players.ps1、OptimizeBankEBank.ps1 等），自动生成干净的 Windows PowerShell 离线安装脚本
install_all.ps1，并输出：
  dist/OnePlusPadPro-WoA-DriverPack-latest.zip

说明：驱动版本（QcomPower / Adreno750 / QcomIris 等）一律在打包时从
dist/drivers/<驱动名>/<驱动名>.inf 的 DriverVer 动态解析并写入 MANIFEST.json，
本脚本不硬编码任何驱动版本号，避免出现过期版本说明。

压缩包内容（扁平根目录，解压即用）：
  install_all.ps1         一键离线安装脚本（自动导入证书 / 校验 SHA256 / 安全安装）
  ConfigureGpuVideoEnv.cmd  单独配置 GPU 视频 Machine 环境变量（D3D11 Video ZC 解码用）
  MANIFEST.json           版本号清单（驱动版本、DriverVer 日期、硬件 ID、文件清单、UEFI 镜像、tools 工具）
  SHA256SUMS.txt          包内全部文件（除自身）的 SHA-256 校验清单
  cert/wincaihong_test.cer
  drivers/<13 个核心驱动>/  （QcomIris 额外包含 iris_verify.exe / WinQcomIrisMft*.dll / vpu33_4v.mbn）
  tools/CaihongControlCenter/CaihongControlCenter.cs
  tools/CaihongControlCenter/CaihongArmouryUI.cs
  tools/CaihongControlCenter/CaihongBleHandoff.cs
  tools/CaihongControlCenter/install_control_center.ps1
  tools/OptimizeEdge4K60.ps1
  tools/DailyPolish/ConfigureAdaptiveBrightness.ps1
  tools/DailyPolish/CaihongAudioOrientation.ps1
  tools/DailyPolish/VerifyBluetoothHfpAndAudio.ps1
  tools/DailyPolish/VerifyLidSleepWake.ps1
  tools/DailyPolish/OptimizeTabletSystem.ps1
  tools/DailyPolish/OptimizeModernStandby.ps1
  tools/DailyPolish/VerifyDpAndComms.ps1
  tools/DailyPolish/CaihongBootSwitch.cs
  tools/DailyPolish/OptimizeWin11TabletDebloat.ps1
  tools/DailyPolish/Configure4K60Players.ps1
  tools/DailyPolish/OptimizeBankEBank.ps1
  uefi/UEFI-caihong.img
  uefi/UEFI-caihong-s0ix-test.img
  uefi/UEFI-caihong/scripts/pack_single_slot_boot.py   单槽位 boot_a 三合一无损引导打包器
  uefi/UEFI-caihong/BootShim/BootShim.Dualboot.S       BootShim.Dualboot 源码
  uefi/UEFI-caihong/out/BootShim.Dualboot.bin          BootShim.Dualboot 二进制（<= 4 KiB）
  uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md   单槽位三合一快速指南（中英）
  （192 MiB 的 boot_a_tripleboot.img 不打入 zip，按 README 在本地用打包器生成）

用法:
  python3 scripts/pack_release.py
  python3 scripts/pack_release.py --list
  python3 scripts/pack_release.py --out /path/to/custom.zip
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
import time
import zipfile
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"
DIST_DRIVERS = DIST / "drivers"
DIST_CERT = DIST / "cert" / "wincaihong_test.cer"
DEFAULT_OUT = DIST / "OnePlusPadPro-WoA-DriverPack-latest.zip"

# 随包分发的 16 个日常体验工具（相对仓库根目录；缺任一文件即报错，zip 内保持相同 tools/... 路径）。
# 含 CaihongControlCenter 4 个文件、CaihongBootSwitch.cs、OptimizeWin11TabletDebloat.ps1、
# Configure4K60Players.ps1、OptimizeBankEBank.ps1。
REQUIRED_TOOL_FILES = (
    "tools/CaihongControlCenter/CaihongControlCenter.cs",
    "tools/CaihongControlCenter/CaihongArmouryUI.cs",
    "tools/CaihongControlCenter/CaihongBleHandoff.cs",
    "tools/CaihongControlCenter/install_control_center.ps1",
    "tools/OptimizeEdge4K60.ps1",
    "tools/DailyPolish/ConfigureAdaptiveBrightness.ps1",
    "tools/DailyPolish/CaihongAudioOrientation.ps1",
    "tools/DailyPolish/VerifyBluetoothHfpAndAudio.ps1",
    "tools/DailyPolish/VerifyLidSleepWake.ps1",
    "tools/DailyPolish/OptimizeTabletSystem.ps1",
    "tools/DailyPolish/OptimizeModernStandby.ps1",
    "tools/DailyPolish/VerifyDpAndComms.ps1",
    "tools/DailyPolish/CaihongBootSwitch.cs",
    "tools/DailyPolish/OptimizeWin11TabletDebloat.ps1",
    "tools/DailyPolish/Configure4K60Players.ps1",
    "tools/DailyPolish/OptimizeBankEBank.ps1",
    "tools/DailyPolish/VerifyWoAAcceptance.ps1",
)

# 与 scripts/build_all_drivers.py / scripts/deploy_woa_suite.py 的 CORE_DRIVERS 顺序保持一致
CORE_DRIVERS = [
    "SM8550Perf",
    "ShengKeys",
    "QcomPower",
    "CaihongPogo",
    "CaihongAudio",
    "QcomUsb",
    "QcomBt7850",
    "NovatekTouch",
    "WinShengGptGuard",
    "QcomSensors",
    "QcomCamera",
    "QcomIris",
    "Adreno750",
]

GPU_DRIVER = "Adreno750"
IRIS_DRIVER = "QcomIris"

# 单槽位 boot_a 三合一无损引导打包工具（轻量源码 + BootShim + README，存在即随包归档）。
# 192 MiB 原始 boot_a_tripleboot.img 严禁打入 zip（会令压缩包膨胀 3 倍以上），由用户本地运行打包器生成。
SINGLE_SLOT_PACKER_FILES = (
    "uefi/UEFI-caihong/scripts/pack_single_slot_boot.py",
    "uefi/UEFI-caihong/BootShim/BootShim.Dualboot.S",
    "uefi/UEFI-caihong/out/BootShim.Dualboot.bin",
    "uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md",
)
SINGLE_SLOT_README = "uefi/UEFI-caihong/SINGLE_SLOT_TRIPLEBOOT_README.md"
SINGLE_SLOT_EXCLUDED_RAW_IMAGES = ("boot_a_tripleboot.img",)

# QcomIris 发布包必须包含的签名/固件/MFT 产物（dist/drivers/QcomIris 下缺一即报错）。
QCOMIRIS_REQUIRED_FILES = (
    "WinQcomIrisMft.dll",
    "WinQcomIrisMft_x86.dll",
    "vpu33_4v.mbn",
)

# iris_verify.exe 由 scripts/build_iris.py 编译到 /tmp/iris_verify_build/（不在签名 INF 复制清单内），
# 打包时原样收入 drivers/QcomIris/iris_verify.exe，不修改 dist/drivers 目录。
QCOMIRIS_TOOL_FILES = (
    {
        "name": "iris_verify.exe",
        "env_override": "QCOMIRIS_VERIFY_EXE",
        "candidates": (
            DIST_DRIVERS / "QcomIris" / "iris_verify.exe",
            Path("/tmp/iris_verify_build/iris_verify.exe"),
        ),
    },
)

# 出箱即用的 Adreno750 D3D11 Video Zero-Copy（AV1 / VP9 / HEVC / H.264）Machine 环境变量。
GPU_VIDEO_ENV_VARS = (
    ("ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE", "1"),
    ("ADRENO_D3D11_VIDEO_ZC", "1"),
    ("ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA", "1"),
)
GPU_VIDEO_ENV_SCRIPT = "ConfigureGpuVideoEnv.cmd"

# 无对应 ACPI 节点时需要自动创建的 ROOT 设备节点（ClassGuid 与 INF 保持一致）
ROOT_NODE_SPECS = {
    "QcomSensors": {
        "root_id": r"ROOT\QcomSensors",
        "acpi_id": r"ACPI\CAIH0008",
        "class_guid": "745a17a0-74d3-11d0-b6fe-00a0c90f57da",
        "description": "OnePlus Pad Pro Sensor Hub (OPD2404 ADSP ALS + Accel + Gyro HID)",
    },
    "QcomCamera": {
        "root_id": r"ROOT\QcomCamera",
        "acpi_id": r"ACPI\CAIH0009",
        "class_guid": "ca3e7ab9-b4c3-4ae6-8251-579ef933890f",
        "description": "OnePlus Pad Pro (OPD2404 / SM8650) Front & Rear Camera",
    },
    "QcomIris": {
        "root_id": r"ROOT\QcomIris",
        "acpi_id": r"ACPI\CAIH000A",
        "class_guid": "4d36e96c-e325-11ce-bfc1-08002be10318",
        "description": "Qualcomm SM8650 Iris v3.3 Hardware Video Decoder & Encoder",
    },
}

UEFI_IMAGES = [
    {
        "src": DIST / "UEFI-caihong.img",
        "arcname": "uefi/UEFI-caihong.img",
        "channel": "stable",
        "note": "稳定版 UEFI（2026-12-27 构建；boot-win11.sh SHA 锁定此镜像）",
    },
    {
        "src": DIST / "UEFI-caihong-s0ix-test.img",
        "arcname": "uefi/UEFI-caihong-s0ix-test.img",
        "channel": "s0ix-experimental",
        "note": "S0ix / Modern Standby 实验测试版 UEFI（仅作实验测试）",
    },
]

SKIP_FILENAMES = {".DS_Store", "Thumbs.db", "wincaihong_test.cer"}

# --------------------------------------------------------------------------
# PowerShell offline installer template
# --------------------------------------------------------------------------
INSTALL_PS_TEMPLATE = r'''#requires -Version 5.1
<#
.SYNOPSIS
    OnePlus Pad Pro (OPD2404 / caihong, SM8650) Windows 11 ARM64 WoA 离线驱动包一键安装脚本.
.DESCRIPTION
    由 scripts/pack_release.py 自动生成（包版本 @@PACK_VERSION@@），纯本地离线运行.
    - 自动校验 SHA256SUMS.txt 文件完整性
    - 自动导入测试证书 wincaihong_test.cer 到 LocalMachine\Root 与 LocalMachine\TrustedPublisher
    - 按安全顺序安装 13 个核心驱动
    - QcomPower 服务运行中时仅暂存（pnputil /add-driver 不带 /install），绝不热替换，重启后生效
    - Adreno750 (GPU) 默认仅暂存（pnputil /add-driver 不带 /install），绝不热切换导致当前屏幕黑屏；
      仅当显式指定 -LiveGpuHotSwap 时才执行 /install 在线热安装；结束后显示重启提醒横幅
    - WinShengGptGuard 作为 boot-start DiskDrive UpperFilter 安全配置，严格位于 partmgr 之前
    - 自动为 QcomSensors / QcomCamera / QcomIris 创建 ROOT\... 设备节点（无对应 ACPI 节点时）
    - 安装结束后自动调用 Write-VolumeCache -DriveLetter C 刷新 NTFS 卷缓存（安全 try/catch），
      将新写入的 .sys/.exe 脏页立即落盘到 UFS，避免平板意外复位回滚导致 Code 39
    - 可选运行包内 tools\ 日常体验工具（默认不启用，行为与旧版完全一致）：
        -InstallControlCenter         编译安装 Caihong Control Center（托盘控制中心）
        -OptimizeEdge4K60             配置 Edge/Chrome 4K60 硬件解码并开启自适应亮度
        -ConfigureAdaptiveBrightness  校准 Windows 自适应亮度 ALS lux-to-nits 曲线
        -WithDailyUx                  一键启用以上三项（-StageOnly 时自动跳过）
.PARAMETER SkipGpu
    跳过 Adreno750（GPU）驱动包，不安装也不暂存.
.PARAMETER WithGpu
    兼容保留参数（不再触发热安装）；Adreno750 默认仅暂存，在线热安装请显式指定 -LiveGpuHotSwap.
.PARAMETER LiveGpuHotSwap
    显式允许对 Adreno750 执行在线热安装（pnputil /add-driver /install）。默认禁止；
    仅暂存到 DriverStore，重启后由 Windows 在启动阶段干净绑定，避免热切换导致当前显示黑屏.
.PARAMETER StageOnly
    仅暂存全部驱动包（pnputil /add-driver，不带 /install），不改设备绑定/服务/过滤器，重启后生效.
.PARAMETER InstallControlCenter
    安装完成后运行 tools\CaihongControlCenter\install_control_center.ps1 -NoElevate.
.PARAMETER OptimizeEdge4K60
    安装完成后运行 tools\OptimizeEdge4K60.ps1 -EnableAdaptiveBrightness.
.PARAMETER ConfigureAdaptiveBrightness
    安装完成后运行 tools\DailyPolish\ConfigureAdaptiveBrightness.ps1.
.PARAMETER WithDailyUx
    便捷开关：等同同时指定 -InstallControlCenter、-OptimizeEdge4K60、-ConfigureAdaptiveBrightness；
    与 -StageOnly 同时使用时自动跳过，不修改系统.
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install_all.ps1
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -SkipGpu
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithGpu
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -LiveGpuHotSwap
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -StageOnly
.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithDailyUx
#>
[CmdletBinding()]
param(
    [switch]$SkipGpu,
    [switch]$WithGpu,
    [switch]$LiveGpuHotSwap,
    [switch]$StageOnly,
    [switch]$InstallControlCenter,
    [switch]$OptimizeEdge4K60,
    [switch]$ConfigureAdaptiveBrightness,
    [switch]$WithDailyUx
)

$ErrorActionPreference = 'Stop'
if ($SkipGpu -and $WithGpu) {
    throw '参数冲突：-SkipGpu 与 -WithGpu 不能同时使用。'
}
if ($SkipGpu -and $LiveGpuHotSwap) {
    throw '参数冲突：-SkipGpu 与 -LiveGpuHotSwap 不能同时使用。'
}

$ScriptDir = $PSScriptRoot
$CertPath = Join-Path $ScriptDir 'cert\wincaihong_test.cer'
$DriversRoot = Join-Path $ScriptDir 'drivers'
$ToolsRoot = Join-Path $ScriptDir 'tools'
$SumsPath = Join-Path $ScriptDir 'SHA256SUMS.txt'
$LogDir = 'C:\WinCaihong'
$LogFile = Join-Path $LogDir 'install_all.log'
$script:RebootNeeded = $false
$script:GpuStaged = $false
$script:PnpDevices = $null

$DriverOrder = @(@@DRIVER_ORDER@@)

$RootNodeDrivers = @@ROOT_NODE_TABLE@@

$GpuVideoEnvVars = @@GPU_VIDEO_ENV_TABLE@@

function Write-Log {
    param(
        [string]$Message,
        [ValidateSet('INFO', 'OK', 'WARN', 'ERROR')][string]$Level = 'INFO'
    )
    $stamp = Get-Date -Format 'yyyy-MM-dd HH:mm:ss'
    $line = "[$stamp][$Level] $Message"
    switch ($Level) {
        'ERROR' { Write-Host $line -ForegroundColor Red }
        'WARN'  { Write-Host $line -ForegroundColor Yellow }
        'OK'    { Write-Host $line -ForegroundColor Green }
        default { Write-Host $line }
    }
    try {
        Add-Content -LiteralPath $LogFile -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
    } catch {}
}

function Assert-Admin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw '请右键以“管理员身份运行” Windows PowerShell 后再执行本脚本。'
    }
}

function Test-PackIntegrity {
    if (-not (Test-Path -LiteralPath $SumsPath)) {
        Write-Log '未找到 SHA256SUMS.txt，跳过离线包完整性校验。' 'WARN'
        return
    }
    $okCount = 0
    $badCount = 0
    foreach ($line in (Get-Content -LiteralPath $SumsPath -Encoding UTF8)) {
        if (-not $line -or $line.StartsWith('#')) { continue }
        if ($line -match '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
            $expected = $Matches[1].ToLowerInvariant()
            $rel = $Matches[2].Trim()
            $full = Join-Path $ScriptDir ($rel -replace '/', '\')
            if (-not (Test-Path -LiteralPath $full)) {
                Write-Log "缺少文件: $rel" 'ERROR'
                $badCount++
                continue
            }
            $actual = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($actual -ne $expected) {
                Write-Log "SHA-256 不匹配: $rel" 'ERROR'
                $badCount++
            } else {
                $okCount++
            }
        }
    }
    if ($badCount -gt 0) {
        throw "离线包完整性校验失败（$badCount 个文件异常），请重新解压 zip 后重试。"
    }
    Write-Log "完整性校验通过: $okCount 个文件" 'OK'
}

function Import-TestCertificate {
    if (-not (Test-Path -LiteralPath $CertPath)) {
        throw "未找到测试证书: $CertPath"
    }
    foreach ($store in @('Root', 'TrustedPublisher')) {
        $imported = $false
        try {
            Import-Certificate -FilePath $CertPath -CertStoreLocation ("Cert:\LocalMachine\$store") -ErrorAction Stop | Out-Null
            $imported = $true
        } catch {
            $imported = $false
        }
        if (-not $imported) {
            & certutil.exe -addstore -f $store $CertPath | Out-Null
            if ($LASTEXITCODE -ne 0) {
                throw "导入测试证书到 LocalMachine\$store 失败。"
            }
        }
        Write-Log "测试证书已导入 LocalMachine\$store" 'OK'
    }
}

function Initialize-NativeHelper {
    if ('Caihong.WoAInstall' -as [type]) { return }
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

namespace Caihong {
    public static class WoAInstall {
        [StructLayout(LayoutKind.Sequential)]
        public struct SP_DEVINFO_DATA {
            public uint cbSize;
            public Guid ClassGuid;
            public uint DevInst;
            public IntPtr Reserved;
        }

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid classGuid, IntPtr hwndParent);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool SetupDiCreateDeviceInfoW(IntPtr deviceInfoSet, string deviceName, ref Guid classGuid, string deviceDescription, IntPtr hwndParent, uint creationFlags, ref SP_DEVINFO_DATA deviceInfoData);

        [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, uint property, byte[] propertyBuffer, uint propertyBufferSize);

        [DllImport("setupapi.dll", SetLastError = true)]
        private static extern bool SetupDiCallClassInstaller(uint installFunction, IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData);

        [DllImport("setupapi.dll", SetLastError = true)]
        private static extern bool SetupDiDestroyDeviceInfoList(IntPtr deviceInfoSet);

        [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwndParent, string hardwareId, string fullInfPath, uint installFlags, out int rebootRequired);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool MoveFileExW(string existingFileName, string newFileName, uint flags);

        public static string CreateRootDevice(string classGuid, string rootId, string description, string infPath) {
            Guid guid = new Guid(classGuid);
            IntPtr set = SetupDiCreateDeviceInfoList(ref guid, IntPtr.Zero);
            if (set == IntPtr.Zero || set == new IntPtr(-1)) {
                return "SetupDiCreateDeviceInfoList failed (win32=" + Marshal.GetLastWin32Error() + ")";
            }
            SP_DEVINFO_DATA did = new SP_DEVINFO_DATA();
            did.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINFO_DATA));
            try {
                if (!SetupDiCreateDeviceInfoW(set, rootId, ref guid, description, IntPtr.Zero, 1u, ref did)) {
                    return "SetupDiCreateDeviceInfoW failed (win32=" + Marshal.GetLastWin32Error() + ")";
                }
                byte[] hwid = Encoding.Unicode.GetBytes(rootId + "\0\0");
                if (!SetupDiSetDeviceRegistryPropertyW(set, ref did, 1u, hwid, (uint)hwid.Length)) {
                    return "SetupDiSetDeviceRegistryPropertyW failed (win32=" + Marshal.GetLastWin32Error() + ")";
                }
                if (!SetupDiCallClassInstaller(0x19u, set, ref did)) {
                    return "DIF_REGISTERDEVICE failed (win32=" + Marshal.GetLastWin32Error() + ")";
                }
            } finally {
                SetupDiDestroyDeviceInfoList(set);
            }
            int reboot = 0;
            if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, rootId, infPath, 1u, out reboot)) {
                return "UpdateDriverForPlugAndPlayDevicesW failed (win32=" + Marshal.GetLastWin32Error() + ")";
            }
            return reboot != 0 ? "OK|REBOOT" : "OK";
        }

        public static string BindDevice(string hardwareId, string infPath) {
            int reboot = 0;
            if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, infPath, 1u, out reboot)) {
                return "UpdateDriverForPlugAndPlayDevicesW failed (win32=" + Marshal.GetLastWin32Error() + ")";
            }
            return reboot != 0 ? "OK|REBOOT" : "OK";
        }

        public static bool ScheduleReplaceOnReboot(string source, string destination) {
            return MoveFileExW(source, destination, 0x00000001u | 0x00000004u);
        }
    }
}
'@ -Language CSharp
}

function Refresh-PnpCache {
    $script:PnpDevices = @()
    try {
        $script:PnpDevices = @(Get-CimInstance -ClassName Win32_PnPEntity -ErrorAction Stop)
    } catch {
        try {
            $script:PnpDevices = @(Get-PnpDevice -ErrorAction Stop)
        } catch {
            $script:PnpDevices = @()
        }
    }
}

function Find-PnpDeviceByHwid {
    param([string]$Hwid)
    $needle = $Hwid.ToUpperInvariant()
    $prefix = $needle + '\'
    foreach ($d in @($script:PnpDevices)) {
        $id = [string]$d.DeviceID
        if ([string]::IsNullOrEmpty($id)) { $id = [string]$d.InstanceId }
        if ([string]::IsNullOrEmpty($id)) { continue }
        $up = $id.ToUpperInvariant()
        if ($up -eq $needle -or $up.StartsWith($prefix)) {
            $status = [string]$d.Status
            $code = 0
            try {
                if ($null -ne $d.ConfigManagerErrorCode) { $code = [int]$d.ConfigManagerErrorCode }
                elseif ($null -ne $d.Problem) { $code = [int]$d.Problem }
            } catch { $code = 0 }
            return @{
                DeviceId = $id
                Status   = $status
                Code     = $code
                Name     = [string]$d.Name
            }
        }
    }
    return $null
}

function Find-PnpDeviceByAnyHwid {
    param([string[]]$Hwids)
    foreach ($hw in $Hwids) {
        $dev = Find-PnpDeviceByHwid -Hwid $hw
        if ($null -ne $dev) { return $dev }
    }
    return $null
}

function Invoke-Pnputil {
    param(
        [string]$InfPath,
        [switch]$Install
    )
    $pnputilArgs = @('/add-driver', $InfPath)
    if ($Install) { $pnputilArgs += '/install' }
    $raw = & "$env:SystemRoot\System32\pnputil.exe" @pnputilArgs 2>&1 | Out-String
    $code = $LASTEXITCODE
    $text = ($raw -replace '\s+', ' ').Trim()
    if ($text.Length -gt 300) { $text = $text.Substring(0, 300) }
    return @{ Ok = ($code -eq 0); Code = $code; Text = $text }
}

function New-RootDeviceNode {
    param(
        [string]$Name,
        [string]$ClassGuid,
        [string]$RootId,
        [string]$Description,
        [string]$InfPath
    )
    Initialize-NativeHelper
    $res = [Caihong.WoAInstall]::CreateRootDevice($ClassGuid, $RootId, $Description, $InfPath)
    if ($res -like 'OK*') {
        Write-Log "已创建并绑定根设备节点 $RootId ($Name): $res" 'OK'
        if ($res -eq 'OK|REBOOT') { $script:RebootNeeded = $true }
        return $true
    }
    Write-Log "创建根设备节点 $RootId ($Name) 失败: $res" 'ERROR'
    return $false
}

function Install-GptGuard {
    param([string]$DriverDir)
    $inf = Join-Path $DriverDir 'WinShengGptGuard.inf'
    $sysSrc = Join-Path $DriverDir 'WinShengGptGuard.sys'
    $dstSys = Join-Path $env:SystemRoot 'System32\drivers\WinShengGptGuard.sys'

    # 1) 仅把驱动包暂存到 DriverStore（不执行 /install，不触发 DefaultInstall 热安装）
    $stageRes = Invoke-Pnputil -InfPath $inf
    if ($stageRes.Ok) {
        Write-Log 'WinShengGptGuard.inf 已暂存到 DriverStore' 'OK'
    } else {
        Write-Log "pnputil 暂存 WinShengGptGuard.inf 返回 $($stageRes.Code)（非 PnP INF，继续手动安全配置）" 'WARN'
    }

    # 2) 复制驱动文件（若旧文件被占用，则安排重启替换）
    $srcHash = (Get-FileHash -LiteralPath $sysSrc -Algorithm SHA256).Hash
    $copied = $false
    if (Test-Path -LiteralPath $dstSys) {
        $dstHash = (Get-FileHash -LiteralPath $dstSys -Algorithm SHA256).Hash
        if ($dstHash -eq $srcHash) {
            Write-Log 'WinShengGptGuard.sys 已是最新版本' 'OK'
            $copied = $true
        }
    }
    if (-not $copied) {
        $hadExisting = Test-Path -LiteralPath $dstSys
        try {
            Copy-Item -LiteralPath $sysSrc -Destination $dstSys -Force -ErrorAction Stop
            $copied = $true
            Write-Log "已复制 WinShengGptGuard.sys -> $dstSys" 'OK'
        } catch {
            try {
                if ($hadExisting) {
                    & takeown.exe /f $dstSys /a 2>&1 | Out-Null
                    & icacls.exe $dstSys /grant '*S-1-5-32-544:F' '*S-1-5-18:F' 2>&1 | Out-Null
                }
                Copy-Item -LiteralPath $sysSrc -Destination $dstSys -Force -ErrorAction Stop
                $copied = $true
                Write-Log "已复制 WinShengGptGuard.sys -> $dstSys（修复 ACL 后）" 'OK'
            } catch {
                if ($hadExisting) {
                    try {
                        Initialize-NativeHelper
                        $pending = "$dstSys.wincaihong_new"
                        Copy-Item -LiteralPath $sysSrc -Destination $pending -Force -ErrorAction Stop
                        if ([Caihong.WoAInstall]::ScheduleReplaceOnReboot($pending, $dstSys)) {
                            $copied = $true
                            $script:RebootNeeded = $true
                            Write-Log 'WinShengGptGuard.sys 正在使用中，已安排重启时替换（PendingFileRenameOperations）' 'OK'
                        }
                    } catch {
                        $copied = $false
                    }
                }
                if (-not $copied) {
                    Write-Log "复制 WinShengGptGuard.sys 失败: $($_.Exception.Message)" 'ERROR'
                    return $false
                }
            }
        }
    }

    # 3) 注册 boot-start 服务（Start=0 / Type=1 / ErrorControl=1）
    $svcKey = 'HKLM:\SYSTEM\CurrentControlSet\Services\WinShengGptGuard'
    if (-not (Test-Path -LiteralPath $svcKey)) {
        New-Item -Path $svcKey -Force | Out-Null
    }
    Set-ItemProperty -Path $svcKey -Name 'Type' -Type DWord -Value 1
    Set-ItemProperty -Path $svcKey -Name 'Start' -Type DWord -Value 0
    Set-ItemProperty -Path $svcKey -Name 'ErrorControl' -Type DWord -Value 1
    Set-ItemProperty -Path $svcKey -Name 'Group' -Type String -Value 'Filter'
    Set-ItemProperty -Path $svcKey -Name 'ImagePath' -Type ExpandString -Value 'System32\drivers\WinShengGptGuard.sys'
    Set-ItemProperty -Path $svcKey -Name 'DisplayName' -Type String -Value 'WinCaihong UFS GPT Guard Disk Class Upper Filter'
    Write-Log '已配置 boot-start 服务 WinShengGptGuard (Start=0, Type=1, ErrorControl=1)' 'OK'

    # 4) 维护 DiskDrive UpperFilters 顺序：WinShengGptGuard 必须严格位于 partmgr 之前
    $clsKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}'
    $cur = @()
    try {
        $val = (Get-Item -LiteralPath $clsKey -ErrorAction Stop).GetValue('UpperFilters', $null)
        if ($null -ne $val) { $cur = @([string[]]$val) }
    } catch {
        $cur = @()
    }
    $clean = @()
    foreach ($it in $cur) {
        if ([string]::IsNullOrWhiteSpace($it)) { continue }
        if ($it.Trim() -ieq 'WinShengGptGuard') { continue }
        $clean += $it.Trim()
    }
    $updated = New-Object System.Collections.Generic.List[string]
    $inserted = $false
    if ($clean -inotcontains 'partmgr') {
        $updated.Add('WinShengGptGuard')
        $updated.Add('partmgr')
        $inserted = $true
    }
    foreach ($it in $clean) {
        if (-not $inserted -and ($it -ieq 'partmgr')) {
            $updated.Add('WinShengGptGuard')
            $inserted = $true
        }
        $updated.Add([string]$it)
    }
    if (-not $inserted) { $updated.Add('WinShengGptGuard') }
    Set-ItemProperty -Path $clsKey -Name 'UpperFilters' -Type MultiString -Value ([string[]]$updated.ToArray())
    Write-Log "DiskDrive UpperFilters: [$($cur -join ', ')] -> [$($updated -join ', ')]" 'OK'
    $script:RebootNeeded = $true
    return $true
}

function Set-GpuVideoEnvironment {
    $changed = $false
    foreach ($envName in @($GpuVideoEnvVars.Keys)) {
        $want = [string]$GpuVideoEnvVars[$envName]
        $cur = [Environment]::GetEnvironmentVariable($envName, 'Machine')
        if ($cur -ne $want) {
            [Environment]::SetEnvironmentVariable($envName, $want, 'Machine')
            $changed = $true
            Write-Log "GPU 视频环境变量已设置: $envName=$want（原值: $cur）" 'OK'
        } else {
            Write-Log "GPU 视频环境变量已就绪: $envName=$want" 'INFO'
        }
        $got = [Environment]::GetEnvironmentVariable($envName, 'Machine')
        if ($got -ne $want) {
            throw "设置 GPU 视频环境变量失败: $envName (期望 $want，实际 $got)"
        }
    }
    return $changed
}

function Write-DailyUxTip {
    Write-Log '--------------------------------------------------------------------' 'INFO'
    Write-Log '提示: 本离线包 tools\ 目录附带日常体验工具，可用 -WithDailyUx 一键启用（与 -StageOnly 同用时自动跳过）:' 'INFO'
    Write-Log '  powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithDailyUx' 'INFO'
    Write-Log '  也可单独指定: -InstallControlCenter、-OptimizeEdge4K60、-ConfigureAdaptiveBrightness' 'INFO'
    Write-Log '  手动脚本: tools\CaihongControlCenter\install_control_center.ps1 (-NoElevate)、tools\OptimizeEdge4K60.ps1 (-EnableAdaptiveBrightness)、tools\DailyPolish\ConfigureAdaptiveBrightness.ps1、tools\DailyPolish\CaihongAudioOrientation.ps1' 'INFO'
    Write-Log '  其它工具: tools\DailyPolish\CaihongBootSwitch.cs（编译使用）、tools\DailyPolish\OptimizeWin11TabletDebloat.ps1 (-CheckOnly/-Apply/-Restore)、tools\DailyPolish\Configure4K60Players.ps1 (-CheckOnly/-Apply/-Restore，4K60 MPV/Edge/Media Foundation/PotPlayer 配置与诊断)、tools\DailyPolish\OptimizeBankEBank.ps1 (-CheckOnly/-Apply/-Restore，ABC/ICBC/PSBC 网银 U-Key 与高 DPI 优化)' 'INFO'
    Write-Log '  说明: 驱动版本以 MANIFEST.json 与 dist/drivers/<驱动名>/<驱动名>.inf 的 DriverVer 为准，本脚本不硬编码版本号' 'INFO'
}

function Invoke-ToolScript {
    param(
        [string]$Label,
        [string]$ToolFile,
        [string[]]$ToolArgs = @()
    )
    if (-not (Test-Path -LiteralPath $ToolFile)) {
        Write-Log "未找到工具脚本 ${Label}: $ToolFile" 'ERROR'
        return $false
    }
    $psExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if (-not (Test-Path -LiteralPath $psExe)) { $psExe = 'powershell.exe' }
    $cmdArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $ToolFile) + @($ToolArgs)
    Write-Log "运行日常体验工具 ${Label}: $ToolFile $($ToolArgs -join ' ')" 'INFO'
    try {
        & $psExe @cmdArgs | Out-Host
        $code = $LASTEXITCODE
    } catch {
        Write-Log "工具 ${Label} 启动失败: $($_.Exception.Message)" 'ERROR'
        return $false
    }
    if ($code -ne 0) {
        Write-Log "工具 ${Label} 退出码 $code，请查看上方输出" 'ERROR'
        return $false
    }
    Write-Log "工具 ${Label} 执行完成" 'OK'
    return $true
}

function Invoke-DailyUxTools {
    param(
        [bool]$RunControlCenter,
        [bool]$RunEdge4K60,
        [bool]$RunAdaptiveBrightness
    )
    $toolFailed = 0
    if ($RunControlCenter) {
        $ccScript = Join-Path (Join-Path $ToolsRoot 'CaihongControlCenter') 'install_control_center.ps1'
        if (-not (Invoke-ToolScript -Label 'CaihongControlCenter' -ToolFile $ccScript -ToolArgs @('-NoElevate'))) {
            $toolFailed++
        }
    }
    if ($RunEdge4K60) {
        $edgeScript = Join-Path $ToolsRoot 'OptimizeEdge4K60.ps1'
        if (-not (Invoke-ToolScript -Label 'OptimizeEdge4K60' -ToolFile $edgeScript -ToolArgs @('-EnableAdaptiveBrightness'))) {
            $toolFailed++
        }
    }
    if ($RunAdaptiveBrightness) {
        $abScript = Join-Path (Join-Path $ToolsRoot 'DailyPolish') 'ConfigureAdaptiveBrightness.ps1'
        if (-not (Invoke-ToolScript -Label 'ConfigureAdaptiveBrightness' -ToolFile $abScript -ToolArgs @())) {
            $toolFailed++
        }
    }
    return $toolFailed
}

function Flush-NtfsVolumeCache {
    try {
        Write-VolumeCache -DriveLetter C -ErrorAction Stop | Out-Null
        Write-Log '已刷新 NTFS 卷缓存 (Write-VolumeCache -DriveLetter C)，新写入的 .sys/.exe 脏页已落盘到 UFS（防止意外复位回滚至 Code 39）' 'OK'
        return $true
    } catch {
        Write-Log "刷新 NTFS 卷缓存失败（非致命，重启前请稍候等待写入完成）: $($_.Exception.Message)" 'WARN'
        return $false
    }
}

function Invoke-Main {
    Assert-Admin
    New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
    Write-Log '===================================================================='
    Write-Log 'OnePlus Pad Pro (OPD2404 / caihong) WoA 离线驱动包一键安装开始（包版本 @@PACK_VERSION@@）'
    $modeText = if ($StageOnly) { 'StageOnly（仅暂存，重启后生效）' } else { '按安全策略安装并绑定设备' }
    Write-Log "模式: $modeText | SkipGpu=$SkipGpu | WithGpu=$WithGpu | LiveGpuHotSwap=$LiveGpuHotSwap | InstallControlCenter=$InstallControlCenter | OptimizeEdge4K60=$OptimizeEdge4K60 | ConfigureAdaptiveBrightness=$ConfigureAdaptiveBrightness | WithDailyUx=$WithDailyUx"
    if ($StageOnly -and $LiveGpuHotSwap) {
        Write-Log '-StageOnly 与 -LiveGpuHotSwap 同时指定：-StageOnly 生效，Adreno750 仍仅暂存，不执行 /install。' 'WARN'
    }

    Test-PackIntegrity
    Import-TestCertificate

    if ($SkipGpu) {
        Write-Log '跳过 GPU 视频环境变量配置（已指定 -SkipGpu）' 'INFO'
    } else {
        if (Set-GpuVideoEnvironment) { $script:RebootNeeded = $true }
    }

    $rows = @()
    $failed = 0
    foreach ($name in $DriverOrder) {
        $dir = Join-Path $DriversRoot $name
        $inf = Join-Path $dir ($name + '.inf')
        $ver = ''
        if (Test-Path -LiteralPath $inf) {
            $m = Select-String -LiteralPath $inf -Pattern 'DriverVer\s*=\s*[^,]+,\s*([0-9][0-9.]*)' | Select-Object -First 1
            if ($m) { $ver = $m.Matches[0].Groups[1].Value }
        }
        if (-not (Test-Path -LiteralPath $inf)) {
            Write-Log "缺少驱动 INF: $inf" 'ERROR'
            $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'FAIL'; Detail = 'INF missing' }
            $failed++
            continue
        }

        if ($name -eq 'Adreno750' -and $SkipGpu) {
            Write-Log "跳过 $name ($ver)：已指定 -SkipGpu" 'INFO'
            $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'SKIP'; Detail = '-SkipGpu' }
            continue
        }

        if ($StageOnly) {
            if ($name -eq 'WinShengGptGuard') {
                $r0 = Invoke-Pnputil -InfPath $inf
                if ($r0.Ok) {
                    Write-Log "暂存 $name ($ver)：已进入 DriverStore（未 /install）" 'OK'
                    $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'STAGE'; Detail = 'DriverStore staged; activate without -StageOnly' }
                } else {
                    Write-Log "暂存 $name ($ver)：非 PnP INF 未进入 DriverStore（包内已自带，正式安装时自动配置）" 'WARN'
                    $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'STAGE'; Detail = 'packaged; activation deferred' }
                }
                $script:RebootNeeded = $true
                continue
            }
            $rs = Invoke-Pnputil -InfPath $inf
            if ($rs.Ok) {
                Write-Log "暂存 $name ($ver)：已进入 DriverStore（未 /install）" 'OK'
                if ($name -eq 'Adreno750') { $script:GpuStaged = $true }
                $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'STAGE'; Detail = 'DriverStore staged' }
            } else {
                Write-Log "暂存 $name ($ver) 失败 (rc=$($rs.Code)): $($rs.Text)" 'ERROR'
                $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'FAIL'; Detail = $rs.Text }
                $failed++
            }
            continue
        }

        if ($name -eq 'WinShengGptGuard') {
            if (Install-GptGuard -DriverDir $dir) {
                Write-Log "安装 $name ($ver)：boot-start GPT 过滤器已配置，重启后生效" 'OK'
                $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'CONFIG'; Detail = 'boot-start filter; reboot required' }
            } else {
                $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'FAIL'; Detail = 'GPT guard install failed' }
                $failed++
            }
            continue
        }

        $mode = 'install'
        $detail = ''
        if ($name -eq 'QcomPower') {
            $svc = Get-Service -Name 'QcomPower' -ErrorAction SilentlyContinue
            if ($null -ne $svc -and $svc.Status -eq 'Running') {
                $mode = 'stage'
                $detail = 'QcomPower 服务运行中，仅暂存不热替换；重启后生效'
            }
        } elseif ($name -eq 'Adreno750') {
            # 安全默认：GPU 驱动绝不在线热切换（pnputil /install 会导致当前显示直接黑屏）。
            # 仅当用户显式指定 -LiveGpuHotSwap 时才允许 /install。
            if ($LiveGpuHotSwap) {
                $mode = 'install'
                $detail = '-LiveGpuHotSwap 已显式指定：允许在线热安装 Adreno750（可能导致屏幕黑屏）'
                Write-Log '警告: 已显式指定 -LiveGpuHotSwap，将对 Adreno750 执行在线热安装；若屏幕黑屏请强制重启恢复。' 'WARN'
            } else {
                $mode = 'stage'
                $script:GpuStaged = $true
                if ($WithGpu) {
                    $detail = '-WithGpu 兼容保留不再热安装；Adreno750 默认仅暂存，如需在线热切换请显式指定 -LiveGpuHotSwap；请重启 Windows 由启动阶段干净绑定'
                } else {
                    $detail = 'Adreno750 默认仅暂存（无 /install，避免热切换导致当前屏幕黑屏）；请重启 Windows 由启动阶段干净绑定'
                }
            }
        }

        $installFlag = ($mode -eq 'install')
        $res = Invoke-Pnputil -InfPath $inf -Install:$installFlag
        if (-not $res.Ok) {
            Write-Log "安装 $name ($ver) 失败 (rc=$($res.Code)): $($res.Text)" 'ERROR'
            $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'FAIL'; Detail = $res.Text }
            $failed++
            continue
        }

        if ($mode -eq 'stage') {
            $script:RebootNeeded = $true
            if ($name -eq 'Adreno750') {
                $script:GpuStaged = $true
                Write-Log '【需要重启】Adreno750 已仅暂存（未热安装）；请重启 Windows，启动阶段会干净绑定新 GPU 驱动，避免黑屏。' 'WARN'
            }
            Write-Log "暂存 $name ($ver)：$detail" 'WARN'
            $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = 'STAGE'; Detail = $detail }
            continue
        }

        $action = 'INSTALL'
        $rowDetail = $detail
        if ($name -eq 'Adreno750') { $script:RebootNeeded = $true }
        Write-Log "安装 $name ($ver)：pnputil /add-driver /install 成功 $detail" 'OK'

        if ($RootNodeDrivers.ContainsKey($name)) {
            $spec = $RootNodeDrivers[$name]
            Refresh-PnpCache
            $dev = Find-PnpDeviceByAnyHwid -Hwids @($spec.AcpiId, $spec.RootId)
            if ($null -eq $dev) {
                $created = New-RootDeviceNode -Name $name -ClassGuid $spec.ClassGuid -RootId $spec.RootId -Description $spec.Description -InfPath $inf
                if ($created) {
                    $action = 'INSTALL+ROOT'
                    $rowDetail = "created $($spec.RootId)"
                } else {
                    $action = 'FAIL'
                    $rowDetail = "root node $($spec.RootId) create failed"
                    $failed++
                }
            } elseif (($dev.Status -ne 'OK') -or ($dev.Code -ne 0)) {
                $hw = $spec.RootId
                if (-not $dev.DeviceId.ToUpperInvariant().StartsWith('ROOT\')) { $hw = $spec.AcpiId }
                Write-Log "$name 设备 $($dev.DeviceId) 状态=$($dev.Status)/ProblemCode=$($dev.Code)，尝试重新绑定 $hw ..." 'WARN'
                Initialize-NativeHelper
                $bindRes = [Caihong.WoAInstall]::BindDevice($hw, $inf)
                if ($bindRes -like 'OK*') {
                    $action = 'INSTALL+REBIND'
                    $rowDetail = "$hw rebind: $bindRes"
                    if ($bindRes -eq 'OK|REBOOT') { $script:RebootNeeded = $true }
                } else {
                    $script:RebootNeeded = $true
                    $rowDetail = "device present ($($dev.Status)/$($dev.Code)); rebind pending: $bindRes"
                    Write-Log "$name 重新绑定未完成（$bindRes），已标记重启后生效" 'WARN'
                }
            } else {
                $rowDetail = "device OK: $($dev.DeviceId)"
            }
        }
        $rows += [pscustomobject]@{ Driver = $name; Version = $ver; Action = $action; Detail = $rowDetail }
    }

    Write-Log '--------------------------------------------------------------------'
    $rows | Format-Table -AutoSize | Out-String -Width 220 | Write-Host

    $uefiDir = Join-Path $ScriptDir 'uefi'
    if (Test-Path -LiteralPath $uefiDir) {
        Write-Log '离线包附带 UEFI 镜像（本脚本不自动刷写）:' 'INFO'
        Get-ChildItem -LiteralPath $uefiDir -Filter *.img -ErrorAction SilentlyContinue | ForEach-Object {
            Write-Log ("  - uefi\{0} ({1:N0} B)" -f $_.Name, $_.Length) 'INFO'
        }
        Write-Log '临时启动示例: fastboot boot uefi\UEFI-caihong.img（稳定版）或 uefi\UEFI-caihong-s0ix-test.img（S0ix 实验版）' 'INFO'
    }

    $runControlCenter = [bool]$InstallControlCenter
    $runEdge4K60 = [bool]$OptimizeEdge4K60
    $runAdaptiveBrightness = [bool]$ConfigureAdaptiveBrightness
    if ($WithDailyUx) {
        if ($StageOnly) {
            Write-Log '已指定 -StageOnly：跳过 -WithDailyUx 的日常体验工具（不修改系统，重启后也不自动运行）。' 'INFO'
        } else {
            $runControlCenter = $true
            $runEdge4K60 = $true
            $runAdaptiveBrightness = $true
        }
    }

    $toolFailed = 0
    if ($runControlCenter -or $runEdge4K60 -or $runAdaptiveBrightness) {
        Write-Log '--------------------------------------------------------------------'
        Write-Log '开始运行可选的日常体验工具（tools\）...' 'INFO'
        $toolFailed = Invoke-DailyUxTools -RunControlCenter $runControlCenter -RunEdge4K60 $runEdge4K60 -RunAdaptiveBrightness $runAdaptiveBrightness
        if ($toolFailed -gt 0) {
            Write-Log "日常体验工具完成，但有 $toolFailed 个失败。" 'ERROR'
        } else {
            Write-Log '全部选定的日常体验工具执行完成。' 'OK'
        }
    }

    # 自动刷新 NTFS 卷缓存：把新写入的 .sys/.exe 脏页立即刷到 UFS，
    # 避免平板意外复位时文件回滚/损坏（导致驱动 Code 39 无法加载）。
    Write-Log '--------------------------------------------------------------------'
    Flush-NtfsVolumeCache | Out-Null

    if ($script:GpuStaged) {
        Write-Log '====================================================================' 'WARN'
        Write-Log '【需要重启】Adreno750 (GPU) 驱动默认仅暂存到 DriverStore（未执行 /install 热切换）。' 'WARN'
        Write-Log '请立即重启 Windows：重启后系统会在启动阶段干净绑定新 Adreno750 驱动，避免在线热切换导致当前屏幕黑屏。' 'WARN'
        Write-Log '    Restart-Computer -Force' 'WARN'
        Write-Log '====================================================================' 'WARN'
        $script:RebootNeeded = $true
    }

    if ($failed -gt 0 -or $toolFailed -gt 0) {
        Write-Log "完成，但有 $failed 个驱动处理失败、$toolFailed 个日常体验工具失败，请查看日志: $LogFile" 'ERROR'
        Write-DailyUxTip
        return 1
    }
    if ($script:RebootNeeded) {
        Write-Log '存在暂存驱动/过滤器配置变更，请重启 Windows 使其生效: Restart-Computer -Force' 'WARN'
    } else {
        Write-Log '所有选定驱动已安装并绑定完成（涉及内核驱动替换时建议重启一次 Windows）。' 'OK'
    }
    Write-Log "安装日志: $LogFile" 'INFO'
    Write-DailyUxTip
    return 0
}

try {
    $rc = Invoke-Main
    exit $rc
} catch {
    $msg = $_.Exception.Message
    Write-Host ("[ERROR] " + $msg) -ForegroundColor Red
    try {
        $stamp = Get-Date -Format 'yyyy-MM-dd HH:mm:ss'
        Add-Content -LiteralPath $LogFile -Value "[$stamp][ERROR] $msg" -Encoding UTF8
    } catch {}
    exit 1
}
'''


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_inf_driverver(inf_path: Path) -> tuple[str, str]:
    text = inf_path.read_text(encoding="utf-8", errors="replace")
    m = re.search(r"(?im)^\s*DriverVer\s*=\s*([^,\r\n]+),\s*([0-9][0-9.]*)", text)
    if not m:
        raise SystemExit(f"[ERROR] 无法从 INF 解析 DriverVer: {inf_path}")
    return m.group(1).strip(), m.group(2).strip()


def parse_inf_hwids(inf_path: Path) -> list[str]:
    text = inf_path.read_text(encoding="utf-8", errors="replace")
    seen: set[str] = set()
    out: list[str] = []
    for hwid in re.findall(r"(?i)\b((?:ACPI|ROOT)\\[A-Za-z0-9_]+)", text):
        key = hwid.lower()
        if key not in seen:
            seen.add(key)
            out.append(hwid)
    return out


def collect_driver(name: str) -> dict:
    pkg_dir = DIST_DRIVERS / name
    if not pkg_dir.is_dir():
        raise SystemExit(f"[ERROR] 缺少驱动目录: {pkg_dir}")
    inf_path = pkg_dir / f"{name}.inf"
    sys_path = pkg_dir / f"{name}.sys"
    cat_path = pkg_dir / f"{name}.cat"
    missing = [str(p) for p in (inf_path, sys_path, cat_path) if not p.is_file()]
    if missing:
        raise SystemExit(f"[ERROR] 驱动 {name} 缺少必要产物: {', '.join(missing)}")

    date_str, version = parse_inf_driverver(inf_path)
    hwids = parse_inf_hwids(inf_path)

    files: list[dict] = []
    for p in sorted(pkg_dir.rglob("*")):
        if not p.is_file():
            continue
        if p.name in SKIP_FILENAMES or p.name.startswith("."):
            continue
        rel = p.relative_to(pkg_dir).as_posix()
        files.append({
            "path": rel,
            "arcname": f"drivers/{name}/{rel}",
            "src": p,
            "size": p.stat().st_size,
            "sha256": sha256_file(p),
        })

    external_tools: list[dict] = []
    if name == IRIS_DRIVER:
        present = {f["path"] for f in files}
        missing = [fn for fn in QCOMIRIS_REQUIRED_FILES if fn not in present]
        if missing:
            raise SystemExit(f"[ERROR] QcomIris 发布包缺少必要产物: {', '.join(missing)}")
        for req in QCOMIRIS_REQUIRED_FILES:
            if (pkg_dir / req).stat().st_size <= 0:
                raise SystemExit(f"[ERROR] QcomIris 产物为空文件: {pkg_dir / req}")
        for tool in QCOMIRIS_TOOL_FILES:
            tname = tool["name"]
            if tname in present:
                continue
            candidates = list(tool["candidates"])
            env_override = os.environ.get(tool.get("env_override", ""), "").strip()
            if env_override:
                candidates.insert(0, Path(env_override))
            src = next((p for p in candidates if p.is_file() and p.stat().st_size > 0), None)
            if src is None:
                tried = ", ".join(str(p) for p in candidates)
                raise SystemExit(
                    f"[ERROR] QcomIris 发布包缺少工具 {tname}（不在 dist/drivers/QcomIris 中）；"
                    f"请先运行 scripts/build_iris.py 或设置 {tool.get('env_override')}。已查找: {tried}"
                )
            arcname = f"drivers/{name}/{tname}"
            files.append({
                "path": tname,
                "arcname": arcname,
                "src": src,
                "size": src.stat().st_size,
                "sha256": sha256_file(src),
                "staged_external": True,
            })
            external_tools.append({
                "path": tname,
                "arcname": arcname,
                "src": str(src),
                "size": src.stat().st_size,
                "sha256": sha256_file(src),
            })
    files.sort(key=lambda f: f["path"])

    return {
        "name": name,
        "version": version,
        "driverver_date": date_str,
        "hardware_ids": hwids,
        "package_dir": f"drivers/{name}",
        "inf": f"drivers/{name}/{name}.inf",
        "sys": f"drivers/{name}/{name}.sys",
        "sys_size": sys_path.stat().st_size,
        "sys_sha256": sha256_file(sys_path),
        "files": files,
        "external_tools": external_tools,
    }


def collect_tools() -> list[dict]:
    """收集随包分发的 tools/ 日常体验工具；REQUIRED_TOOL_FILES 缺任一文件即报错退出。"""
    tools: list[dict] = []
    missing: list[str] = []
    for rel in REQUIRED_TOOL_FILES:
        src = ROOT / rel
        if not src.is_file():
            missing.append(rel)
            continue
        if src.stat().st_size <= 0:
            raise SystemExit(f"[ERROR] 工具文件为空: {src}")
        tools.append({
            "path": rel,
            "arcname": rel,
            "src": src,
            "size": src.stat().st_size,
            "sha256": sha256_file(src),
        })
    if missing:
        raise SystemExit(
            "[ERROR] 缺少必需的工具文件（tools/）: " + ", ".join(missing)
        )
    return tools


def collect_single_slot_files() -> list[dict]:
    """收集轻量单槽位 boot_a 三合一 UEFI 无损打包工具文件（存在即归档，缺失则跳过并告警）。

    仅按白名单收集打包脚本 / BootShim 源码 / BootShim.bin / README；
    绝不打包 192 MiB 的 boot_a_tripleboot.img（由用户本地运行打包器生成）。
    """
    files: list[dict] = []
    for rel in SINGLE_SLOT_PACKER_FILES:
        src = ROOT / rel
        if not src.is_file():
            print(f"[pack][WARN] 单槽位三合一打包文件不存在，已跳过: {rel}")
            continue
        if src.stat().st_size <= 0:
            raise SystemExit(f"[ERROR] 单槽位三合一打包文件为空: {src}")
        files.append({
            "path": rel,
            "arcname": rel,
            "src": src,
            "size": src.stat().st_size,
            "sha256": sha256_file(src),
        })
    return files


def ps_single_quote(text: str) -> str:
    return "'" + text.replace("'", "''") + "'"


def build_install_ps(drivers: list[dict], pack_version: str) -> str:
    order_literal = ", ".join(ps_single_quote(d["name"]) for d in drivers)
    lines = ["@{"]
    for name, spec in ROOT_NODE_SPECS.items():
        lines.append(
            "    {name} = @{{ RootId = {root}; AcpiId = {acpi}; ClassGuid = {guid}; Description = {desc} }}".format(
                name=ps_single_quote(name),
                root=ps_single_quote(spec["root_id"]),
                acpi=ps_single_quote(spec["acpi_id"]),
                guid=ps_single_quote(spec["class_guid"]),
                desc=ps_single_quote(spec["description"]),
            )
        )
    lines.append("}")
    root_table = "\n".join(lines)

    env_lines = ["@{"]
    for env_name, env_value in GPU_VIDEO_ENV_VARS:
        env_lines.append(f"    {ps_single_quote(env_name)} = {ps_single_quote(env_value)}")
    env_lines.append("}")
    env_table = "\n".join(env_lines)

    ps = INSTALL_PS_TEMPLATE
    ps = ps.replace("@@PACK_VERSION@@", pack_version)
    ps = ps.replace("@@DRIVER_ORDER@@", order_literal)
    ps = ps.replace("@@ROOT_NODE_TABLE@@", root_table)
    ps = ps.replace("@@GPU_VIDEO_ENV_TABLE@@", env_table)
    # Windows PowerShell 5.1 需要 UTF-8 BOM + CRLF 才能正确解析中文
    ps = ps.replace("\r\n", "\n").replace("\n", "\r\n")
    return ps


def build_gpu_video_env_cmd() -> bytes:
    """生成 ConfigureGpuVideoEnv.cmd：单独设置 3 个 ADRENO_D3D11_VIDEO_* Machine 环境变量。"""
    assignments = " ".join(f"'{k}'='{v}';" for k, v in GPU_VIDEO_ENV_VARS)
    ps_one_liner = (
        "$ErrorActionPreference='Stop'; "
        f"$vars=[ordered]@{{ {assignments} }}; "
        "foreach($k in @($vars.Keys)){ "
        "[Environment]::SetEnvironmentVariable($k, [string]$vars[$k], 'Machine'); "
        "$got=[Environment]::GetEnvironmentVariable($k,'Machine'); "
        "Write-Host ('[OK] ' + $k + '=' + $got); "
        "if($got -ne [string]$vars[$k]){ exit 1 } "
        "}; "
        "Write-Host '[OK] Machine GPU video environment configured. Restart Windows (or sign out) to apply.'"
    )
    lines = [
        "@echo off",
        "setlocal",
        "rem ConfigureGpuVideoEnv.cmd - generated by scripts/pack_release.py",
        "rem Sets Machine-level environment variables for Adreno750 D3D11 Video",
        "rem Zero-Copy decode (AV1 / VP9 / HEVC / H.264 via QcomIris).",
        "rem Requires an elevated (Administrator) command prompt.",
        "net session >nul 2>&1",
        "if errorlevel 1 (",
        "  echo [ERROR] Please run this script as Administrator.",
        "  exit /b 1",
        ")",
        f'powershell -NoProfile -ExecutionPolicy Bypass -Command "{ps_one_liner}"',
        "if errorlevel 1 (",
        "  echo [ERROR] Failed to set ADRENO_D3D11_VIDEO_* Machine environment variables.",
        "  exit /b 1",
        ")",
        "exit /b 0",
    ]
    text = "\r\n".join(lines) + "\r\n"
    return text.encode("ascii")


def write_zip_bytes(zf: zipfile.ZipFile, arcname: str, data: bytes, mode: int = 0o644) -> None:
    zi = zipfile.ZipInfo(arcname, date_time=time.localtime()[:6])
    zi.compress_type = zipfile.ZIP_DEFLATED
    zi.external_attr = (mode & 0xFFFF) << 16
    zf.writestr(zi, data)


def build_pack(out_path: Path, list_only: bool = False) -> int:
    if not DIST_CERT.is_file():
        raise SystemExit(f"[ERROR] 缺少测试证书: {DIST_CERT}")

    drivers = [collect_driver(name) for name in CORE_DRIVERS]
    tools = collect_tools()
    single_slot = collect_single_slot_files()
    versions = ", ".join(f"{d['name']} {d['version']}" for d in drivers)

    print(f"[pack] OnePlus Pad Pro WoA 离线驱动包（{len(drivers)} 个核心驱动 + {len(tools)} 个日常体验工具 + {len(single_slot)} 个单槽位三合一打包文件）")
    for d in drivers:
        hw = ", ".join(d["hardware_ids"]) if d["hardware_ids"] else "-"
        files_n = len(d["files"])
        print(
            f"  {d['name']:<18} {d['version']:<9} DriverVer={d['driverver_date']:<10} "
            f"files={files_n:<2} sys={d['sys_size']:,} B  [{hw}]"
        )
        for tool in d.get("external_tools") or []:
            print(f"      + 外部暂存工具 {tool['path']} <- {tool['src']} ({tool['size']:,} B)")

    print(f"[pack] 日常体验工具 tools/（{len(tools)} 个文件）:")
    tool_width = max((len(t["path"]) for t in tools), default=0)
    for t in tools:
        print(f"  {t['path']:<{tool_width}}  {t['size']:>9,} B  sha256={t['sha256'][:16]}...")

    if single_slot:
        print(f"[pack] 单槽位 boot_a 三合一打包工具（{len(single_slot)} 个文件；已排除 192 MiB boot_a_tripleboot.img）:")
        ss_width = max(len(s["path"]) for s in single_slot)
        for s in single_slot:
            print(f"  {s['path']:<{ss_width}}  {s['size']:>9,} B  sha256={s['sha256'][:16]}...")

    uefi_entries = []
    for item in UEFI_IMAGES:
        src: Path = item["src"]
        if not src.is_file():
            raise SystemExit(f"[ERROR] 缺少 UEFI 镜像: {src}")
        uefi_entries.append({**item, "size": src.stat().st_size, "sha256": sha256_file(src)})

    if list_only:
        print("[pack] --list 仅预览，不生成压缩包。")
        return 0

    generated_at = datetime.now().astimezone()
    pack_version = generated_at.strftime("%Y.%m.%d.%H%M")
    generated_iso = generated_at.isoformat(timespec="seconds")

    ps_text = build_install_ps(drivers, pack_version)
    ps_bytes = ps_text.encode("utf-8-sig")
    cmd_bytes = build_gpu_video_env_cmd()

    manifest = {
        "pack": "OnePlusPadPro-WoA-DriverPack",
        "pack_version": pack_version,
        "generated_at": generated_iso,
        "device": "OnePlus Pad Pro (OPD2404 / caihong, Qualcomm SM8650, Adreno 750)",
        "platform": "Windows 11 ARM64 (WoA)",
        "install_script": "install_all.ps1",
        "install_examples": [
            r"powershell -ExecutionPolicy Bypass -File .\install_all.ps1",
            r"powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -SkipGpu",
            r"powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithGpu",
            r"powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -LiveGpuHotSwap",
            r"powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -StageOnly",
            r"powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -WithDailyUx",
            r"powershell -ExecutionPolicy Bypass -File .\install_all.ps1 -InstallControlCenter",
            r".\ConfigureGpuVideoEnv.cmd",
        ],
        "gpu_driver_policy": {
            "driver": GPU_DRIVER,
            "default_action": "stage-only (pnputil /add-driver without /install; reboot required to bind cleanly)",
            "live_hot_swap_switch": "-LiveGpuHotSwap",
            "note": "Adreno750 默认仅暂存以避免在线热切换黑屏；仅显式指定 -LiveGpuHotSwap 才执行 /install。",
        },
        "ntfs_cache_flush": "Write-VolumeCache -DriveLetter C (safe try/catch at end of install_all.ps1)",
        "gpu_video_env_script": GPU_VIDEO_ENV_SCRIPT,
        "gpu_video_env_vars": {k: v for k, v in GPU_VIDEO_ENV_VARS},
        "gpu_video_env_script_size_bytes": len(cmd_bytes),
        "gpu_video_env_script_sha256": sha256_bytes(cmd_bytes),
        "checksum_file": "SHA256SUMS.txt",
        "driver_count": len(drivers),
        "drivers": [
            {
                "name": d["name"],
                "version": d["version"],
                "driverver_date": d["driverver_date"],
                "hardware_ids": d["hardware_ids"],
                "package_dir": d["package_dir"],
                "inf": d["inf"],
                "sys": d["sys"],
                "sys_size_bytes": d["sys_size"],
                "sys_sha256": d["sys_sha256"],
                "files": [{"path": f["path"], "size_bytes": f["size"], "sha256": f["sha256"]} for f in d["files"]],
                "external_tools": [
                    {"path": t["path"], "source": t["src"], "size_bytes": t["size"], "sha256": t["sha256"]}
                    for t in d.get("external_tools") or []
                ],
            }
            for d in drivers
        ],
        "certificate": {
            "path": "cert/wincaihong_test.cer",
            "size_bytes": DIST_CERT.stat().st_size,
            "sha256": sha256_file(DIST_CERT),
        },
        "tool_count": len(tools),
        "tools": [
            {
                "path": t["path"],
                "size": t["size"],
                "sha256": t["sha256"],
            }
            for t in tools
        ],
        "uefi_images": [
            {
                "path": e["arcname"],
                "channel": e["channel"],
                "note": e["note"],
                "size_bytes": e["size"],
                "sha256": e["sha256"],
            }
            for e in uefi_entries
        ],
        "single_slot_packer": {
            "description": "单槽位 boot_a 三合一无损引导打包器（BootShim.Dualboot + SILICIUM_UEFI.fd 内嵌原厂 boot_a，零 sde GPT 修改，支持 patch/verify/unpatch 与 fastboot flash boot_a 一键恢复）",
            "readme": SINGLE_SLOT_README,
            "files": [
                {"path": f["path"], "size_bytes": f["size"], "sha256": f["sha256"]}
                for f in single_slot
            ],
            "excluded_raw_images": list(SINGLE_SLOT_EXCLUDED_RAW_IMAGES),
        },
        "root_device_nodes": {
            name: {
                "root_id": spec["root_id"],
                "acpi_id": spec["acpi_id"],
                "class_guid": spec["class_guid"],
            }
            for name, spec in ROOT_NODE_SPECS.items()
        },
    }
    manifest_bytes = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode("utf-8")

    # 一键双击平板本地更新脚本（自动提权调用 install_all.ps1，对齐 WOA-SHENG 体验）
    update_bat_bytes = (
        "@echo off\r\n"
        "setlocal\r\n"
        "cd /d \"%~dp0\"\r\n"
        "net session >nul 2>&1\r\n"
        "if %errorlevel% neq 0 (\r\n"
        "  powershell -NoProfile -Command \"Start-Process -FilePath '%~f0' -ArgumentList '%*' -Verb RunAs\"\r\n"
        "  exit /b\r\n"
        ")\r\n"
        "echo === OnePlus Pad Pro (caihong) WoA Driver Pack Updater ===\r\n"
        "powershell -NoProfile -ExecutionPolicy Bypass -File \"%~dp0install_all.ps1\" %*\r\n"
        "echo.\r\n"
        "pause\r\n"
    ).encode("ascii")

    # 汇总所有包内文件（SHA256SUMS.txt 自身不参与自校验）
    payloads: list[tuple[str, bytes | Path, int]] = [
        ("Update-OnTablet.bat", update_bat_bytes, 0o644),
        ("install_all.ps1", ps_bytes, 0o644),
        (GPU_VIDEO_ENV_SCRIPT, cmd_bytes, 0o644),
        ("MANIFEST.json", manifest_bytes, 0o644),
        ("cert/wincaihong_test.cer", DIST_CERT, 0o644),
    ]
    for lic_name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        lic_path = ROOT / lic_name
        if lic_path.is_file():
            payloads.append((lic_name, lic_path, 0o644))
    for d in drivers:
        for f in d["files"]:
            payloads.append((f["arcname"], f["src"], 0o644))
    for t in tools:
        payloads.append((t["arcname"], t["src"], 0o644))
    for e in uefi_entries:
        payloads.append((e["arcname"], e["src"], 0o644))
    for s in single_slot:
        payloads.append((s["arcname"], s["src"], 0o644))

    # 防御性校验：绝不允许 192 MiB 的原始 boot_a_tripleboot.img 被打入发布 zip
    for arcname, _content, _mode in payloads:
        if Path(arcname).name in SINGLE_SLOT_EXCLUDED_RAW_IMAGES:
            raise SystemExit(f"[ERROR] 禁止将原始大镜像打入发布包: {arcname}")

    checksum_lines: list[str] = []
    for arcname, content, _mode in payloads:
        if isinstance(content, bytes):
            digest = sha256_bytes(content)
        else:
            digest = sha256_file(content)
        checksum_lines.append(f"{digest}  {arcname}")
    sums_bytes = ("\n".join(checksum_lines) + "\n").encode("utf-8")

    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = out_path.with_name(out_path.name + ".tmp")
    try:
        with zipfile.ZipFile(tmp_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for arcname, content, _mode in payloads:
                if isinstance(content, bytes):
                    write_zip_bytes(zf, arcname, content)
                else:
                    zf.write(content, arcname)
            write_zip_bytes(zf, "SHA256SUMS.txt", sums_bytes)
        tmp_path.replace(out_path)
    finally:
        if tmp_path.exists():
            tmp_path.unlink()

    zip_size = out_path.stat().st_size
    zip_sha = sha256_file(out_path)
    total_raw = sum(
        len(c) if isinstance(c, bytes) else c.stat().st_size for _a, c, _m in payloads
    ) + len(sums_bytes)
    print(f"[pack] install_all.ps1: {len(ps_bytes):,} B（UTF-8 BOM + CRLF）")
    print(f"[pack] {GPU_VIDEO_ENV_SCRIPT}: {len(cmd_bytes):,} B（Machine 环境变量: "
          + ", ".join(f"{k}={v}" for k, v in GPU_VIDEO_ENV_VARS) + "）")
    print(f"[pack] MANIFEST.json: {len(manifest_bytes):,} B，驱动 {len(drivers)} 个，tools {len(tools)} 个，单槽位三合一 {len(single_slot)} 个")
    print(f"[pack] tools/: {len(tools)} 个日常体验工具文件（已列入 SHA256SUMS.txt）")
    print(f"[pack] single-slot: {len(single_slot)} 个文件已归档（boot_a_tripleboot.img 未打包）")
    print(f"[pack] SHA256SUMS.txt: {len(checksum_lines)} 条文件校验")
    print(f"[pack] 压缩包内文件原始总计: {total_raw:,} B")
    print(f"[OK] 产物: {out_path}")
    print(f"     大小: {zip_size:,} B（{zip_size / (1024 * 1024):.2f} MiB）")
    print(f"     SHA-256: {zip_sha}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(
        description="OnePlus Pad Pro (OPD2404 / caihong) WoA 离线驱动包一键打包工具（Python 3 标准库）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="示例:\n"
        "  python3 scripts/pack_release.py\n"
        "  python3 scripts/pack_release.py --list\n"
        "  python3 scripts/pack_release.py --out /tmp/DriverPack.zip",
    )
    ap.add_argument("--out", type=Path, default=DEFAULT_OUT, help=f"输出 zip 路径（默认 {DEFAULT_OUT.relative_to(ROOT)}）")
    ap.add_argument("--list", action="store_true", help="仅列出将打包的驱动版本、日常体验工具与文件数，不生成 zip")
    args = ap.parse_args()
    return build_pack(args.out, list_only=args.list)


if __name__ == "__main__":
    raise SystemExit(main())
