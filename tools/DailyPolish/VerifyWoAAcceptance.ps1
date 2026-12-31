#requires -Version 5.1
<#
.SYNOPSIS
    一加平板 Pro (OPD2404 / caihong / SM8650) Windows 11 ARM64 WoA 晨检验收健康检查工具。

.DESCRIPTION
    100% 只读 / 零破坏的晨检验收体检脚本，面向一加平板 Pro 的 Windows 11 on ARM (WoA) 日常使用环境。
    脚本不写注册表、不修改服务、不改计划任务、不切换电源方案、不启停进程、不修改任何系统文件，
    仅在显式指定的报告路径写出 HTML 报告与可选 JSON 导出。

    覆盖 8 个中文检查分类（每项输出 PASS / WARN / FAIL 与详情）：
      [1] 核心驱动健康：13 个核心驱动版本与 PRESENT_PNP_ERRORS == 0。
      [2] 显卡与性能安全不变量：Adreno750 EnableRuntimeIfpc == 0（关键安全门）、
          EnableDpu10Mpo == 1、SM8550Perf 实时状态与 ThermalProfile、仅 Balanced 电源方案。
      [3] 电源、快充与原生智能充电：QcomPower State（UsbPowerMw、PowerMaxW、
          ChargeLimitEnable、ChargeLimitPct、ChargeLimitActive、SmartChargeReported == 1、
          电池健康度、EnableFastCharge）。
      [4] 企业网银与 U 盾全链路（农行 / 工行 / 邮储）：USB Selective Suspend AC/DC == 0、
          USB\ROOT_HUB30 禁止断电、NoDriveTypeAutoRun == 0xB5、SCardSvr 与 CertPropSvc
          Automatic + Running、SysWOW64 / System32 的 MSVCP120.dll / MSVCR120.dll 签名有效且
          大于 100 KB、Edge IE Mode 策略与 edge_ie_sitelist.xml、Edge SleepingTabsBlockedForUrls
          银行白名单、DPI 兼容标志、已连接 USB 智能卡 / U 盾设备。
      [5] 4K60 硬件解码与浏览器加速：QcomIris ARM64 / WOW64 MFT 注册、MF 首选解码器、
          三个 ADRENO_D3D11_VIDEO_* 机器级环境变量、Edge HardwareAccelerationModeEnabled == 1。
      [6] 奥创中心 SE 与三系统切换就绪：CaihongControlCenter.exe 运行于 Session >= 1、
          版本 >= 3.7.4.0、C:\WinCaihong\boot_imgs\boot329_boot.img 存在且 SHA-256 前缀
          50d96b71、登录自启计划任务已启用、CaihongBootSwitch.exe 就绪。
      [7] 外设、触控、传感器与音频：CaihongPogo 键盘 / 霍尔状态、蓝牙无线电状态、
          DisplayEnhancementService 运行中（自动亮度）、音频终结点、触控与传感器设备。
      [8] 系统稳定性体检：最近 24 小时 Kernel-Power 41 / BugCheck 事件数、C: 盘剩余空间、
          testsigning 状态（WoA 驱动期望 Yes）。

    输出：
      - 彩色控制台明细与分类汇总表。
      - 自包含 ROG 深色主题 HTML 报告（零外部 CDN 依赖，内联 CSS）。
      - 可选 JSON 导出（-JsonPath）。
      - 退出码：0 = 无 FAIL；1 = 存在任意 FAIL。

.PARAMETER ReportPath
    HTML 报告输出路径，默认 C:\Users\Public\WoA_Acceptance_Report.html。

.PARAMETER JsonPath
    可选 JSON 导出路径，留空则不导出。

.PARAMETER NoHtml
    跳过写出 HTML 报告（仍执行全部检查、控制台汇总与可选 JSON 导出）。

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\VerifyWoAAcceptance.ps1

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\VerifyWoAAcceptance.ps1 -JsonPath C:\Users\Public\WoA_Acceptance.json

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\VerifyWoAAcceptance.ps1 -NoHtml

.NOTES
    版本 1.0.0，UTF-8 with BOM，PowerShell 5.1 兼容，100% 只读 / 零破坏。
#>
[CmdletBinding()]
param(
    [string]$ReportPath = 'C:\Users\Public\WoA_Acceptance_Report.html',
    [string]$JsonPath = '',
    [switch]$NoHtml
)

$ErrorActionPreference = 'Continue'

$script:ToolName = 'VerifyWoAAcceptance.ps1'
$script:ToolVersion = '1.0.0'
$script:Utf8Bom = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $true
$script:Utf8NoBom = New-Object -TypeName System.Text.UTF8Encoding -ArgumentList $false

$script:Categories = @(
    @{ No = 1; Key = 'CoreDrivers'; Title = '核心驱动健康' },
    @{ No = 2; Key = 'GpuPerfInvariants'; Title = '显卡与性能安全不变量' },
    @{ No = 3; Key = 'PowerSmartCharge'; Title = '电源、快充与原生智能充电' },
    @{ No = 4; Key = 'BankEBank'; Title = '企业网银与 U 盾全链路' },
    @{ No = 5; Key = 'Video4K60'; Title = '4K60 硬件解码与浏览器加速' },
    @{ No = 6; Key = 'ControlCenterTripleBoot'; Title = '奥创中心 SE 与三系统切换就绪' },
    @{ No = 7; Key = 'PeripheralsSensorsAudio'; Title = '外设、触控、传感器与音频' },
    @{ No = 8; Key = 'Stability'; Title = '系统稳定性体检' }
)

$script:CategoryTitles = @{
    1 = '核心驱动健康'
    2 = '显卡与性能安全不变量'
    3 = '电源、快充与原生智能充电'
    4 = '企业网银与 U 盾全链路'
    5 = '4K60 硬件解码与浏览器加速'
    6 = '奥创中心 SE 与三系统切换就绪'
    7 = '外设、触控、传感器与音频'
    8 = '系统稳定性体检'
}

$script:DriverSpecs = @(
    @{ Name = 'SM8550Perf'; Kind = 'Pnp'; Expected = '2.5.0.0'; Patterns = @('ACPI\CAIH0001'); Desc = 'SM8650 性能与温控' },
    @{ Name = 'ShengKeys'; Kind = 'Pnp'; Expected = '2.3.2.0'; Patterns = @('ACPI\CAIH0002'); Desc = 'SPMI PDC 物理按键' },
    @{ Name = 'QcomPower'; Kind = 'Pnp'; Expected = '2.6.2.0'; Patterns = @('ACPI\CAIH0003'); Desc = 'ADSP 电量与快充' },
    @{ Name = 'CaihongPogo'; Kind = 'Pnp'; Expected = '1.2.4.1'; Patterns = @('ACPI\CAIH0004', 'ROOT\CAIHPOGO'); Desc = '磁吸键盘与霍尔' },
    @{ Name = 'CaihongAudio'; Kind = 'Pnp'; Expected = '1.2.8.0'; Patterns = @('ACPI\CAIH0005', 'ROOT\CAIHAUD'); Desc = '音频播放与双麦' },
    @{ Name = 'QcomUsb'; Kind = 'Pnp'; Expected = '2.6.3.0'; Patterns = @('ACPI\CAIH0006'); Desc = 'USB-C 与 DP AltMode' },
    @{ Name = 'QcomBt7850'; Kind = 'Pnp'; Expected = '2.2.5.1'; Patterns = @('ACPI\CAIH0007', 'ACPI\QCOM85B0', 'ROOT\CAIHBT'); Desc = '蓝牙 5.3 传输' },
    @{ Name = 'NovatekTouch'; Kind = 'Pnp'; Expected = '2.8.5.0'; Patterns = @('ACPI\NVTK3653'); Desc = '触控与手写笔' },
    @{ Name = 'WinShengGptGuard'; Kind = 'Service'; Expected = '1.0.0.0'; Patterns = @(); Desc = 'GPT 分区保护过滤器' },
    @{ Name = 'QcomSensors'; Kind = 'Pnp'; Expected = '3.0.10.0'; Patterns = @('ACPI\CAIH0008', 'ROOT\QcomSensors', 'ROOT\QcomSensorsHot'); Desc = 'ALS 与运动传感器' },
    @{ Name = 'QcomCamera'; Kind = 'Pnp'; Expected = '5.1.0.0'; Patterns = @('ACPI\CAIH0009', 'ROOT\QcomCamera'); Desc = '前后摄像头' },
    @{ Name = 'QcomIris'; Kind = 'Pnp'; Expected = '2.6.9.5'; Patterns = @('ACPI\CAIH000A', 'ROOT\QcomIris'); Desc = 'VPU3.3 硬件编解码' },
    @{ Name = 'Adreno750'; Kind = 'Pnp'; Expected = '1.3.4.0'; Patterns = @('ACPI\QCOM0750'); Desc = 'Adreno 750 显卡与显示' }
)

$script:Results = New-Object System.Collections.ArrayList
$script:AllPnpEntities = @()
$script:AllSignedDrivers = @()
$script:SignedByDeviceId = @{}
$script:OverallStatus = 'PASS'
$script:ExitCode = 0

$script:RegAdrenoParams = 'HKLM:\SYSTEM\CurrentControlSet\Services\Adreno750\Parameters'
$script:RegAdrenoService = 'HKLM:\SYSTEM\CurrentControlSet\Services\Adreno750'
$script:RegQcomPowerState = 'HKLM:\SYSTEM\CurrentControlSet\Services\QcomPower\State'
$script:RegQcomPowerParams = 'HKLM:\SYSTEM\CurrentControlSet\Services\QcomPower\Parameters'
$script:RegSm8550Params = 'HKLM:\SYSTEM\CurrentControlSet\Services\SM8550Perf\Parameters'
$script:RegEdgePolicy = 'HKLM:\SOFTWARE\Policies\Microsoft\Edge'
$script:RegMachineEnv = 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
$script:RegPogoState = 'HKLM:\SYSTEM\CurrentControlSet\Services\CaihongPogo\State'
$script:RegPogoParams = 'HKLM:\SYSTEM\CurrentControlSet\Services\CaihongPogo\Parameters'
$script:MmAudioBase = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio'
$script:EdgeSiteListPath = 'C:\WinCaihong\DailyPolish\edge_ie_sitelist.xml'
$script:BootImagePath = 'C:\WinCaihong\boot_imgs\boot329_boot.img'
$script:BootImageShaPrefix = '50d96b71'
$script:ControlCenterExe = 'C:\WinCaihong\CaihongControlCenter.exe'
$script:ControlCenterTask = 'CaihongControlCenter'
$script:BootSwitchExe = 'C:\WinCaihong\CaihongBootSwitch.exe'
$script:ControlCenterMinVersion = '3.7.4.0'
$script:QcomIrisClsid = '{7A85501D-3C14-4F90-B217-5348454E4701}'
$script:QcomIrisFriendly = 'Qualcomm SM8650 Iris v3.3 (OPD2404) Hardware Video Decoder'
$script:QcomIrisCategoryGuid = '{D6C02D4B-6833-45B4-971A-05A4B04BAB91}'

function Write-Section {
    param(
        [int]$No,
        [string]$Title
    )
    Write-Host ''
    Write-Host ('=== [' + [string]$No + '/8] ' + $Title + ' ===') -ForegroundColor Cyan
}

function Add-Result {
    param(
        [int]$Category,
        [string]$Name,
        [string]$Status,
        [string]$Detail,
        [string]$Hint = ''
    )
    if (($Status -ne 'PASS') -and ($Status -ne 'WARN') -and ($Status -ne 'FAIL')) {
        $Status = 'WARN'
    }
    $item = [PSCustomObject]@{
        CategoryNo = $Category
        Category = [string]$script:CategoryTitles[$Category]
        Name = $Name
        Status = $Status
        Detail = $Detail
        Hint = $Hint
    }
    [void]$script:Results.Add($item)

    $color = 'Gray'
    if ($Status -eq 'PASS') { $color = 'Green' }
    elseif ($Status -eq 'WARN') { $color = 'Yellow' }
    elseif ($Status -eq 'FAIL') { $color = 'Red' }
    Write-Host ('  [' + $Status + '] ' + $Name + ' - ' + $Detail) -ForegroundColor $color
    if (-not [string]::IsNullOrEmpty($Hint)) {
        Write-Host ('        建议: ' + $Hint) -ForegroundColor DarkGray
    }
}

function Get-RegValueInfo {
    param(
        [string]$Path,
        [string]$Name
    )
    $info = [PSCustomObject]@{ Exists = $false; Value = $null; Kind = '' }
    try {
        if (-not (Test-Path -LiteralPath $Path)) { return $info }
        $key = Get-Item -LiteralPath $Path -ErrorAction Stop
        $names = @($key.GetValueNames())
        foreach ($n in $names) {
            if ([string]$n -ieq $Name) {
                $info.Exists = $true
                try { $info.Kind = [string]$key.GetValueKind($Name) } catch { $info.Kind = '' }
                $info.Value = $key.GetValue($Name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                break
            }
        }
    } catch {
    }
    return $info
}

function Get-NumberOrNull {
    param($Value)
    if ($null -eq $Value) { return $null }
    try {
        $n = [int64]$Value
        if ($n -lt 0) { $n = $n + 4294967296 }
        return $n
    } catch {
        return $null
    }
}

function Get-VersionParts {
    param([string]$Text)
    $m = [regex]::Match([string]$Text, '(\d+)\.(\d+)\.(\d+)\.(\d+)')
    if ($m.Success) {
        return @([int]$m.Groups[1].Value, [int]$m.Groups[2].Value, [int]$m.Groups[3].Value, [int]$m.Groups[4].Value)
    }
    return @()
}

function Test-VersionAtLeast {
    param(
        [string]$Actual,
        [string]$Expected
    )
    $a = @(Get-VersionParts -Text $Actual)
    $e = @(Get-VersionParts -Text $Expected)
    if (($a.Count -lt 4) -or ($e.Count -lt 4)) { return $false }
    for ($i = 0; $i -lt 4; $i++) {
        if ([int]$a[$i] -gt [int]$e[$i]) { return $true }
        if ([int]$a[$i] -lt [int]$e[$i]) { return $false }
    }
    return $true
}

function Initialize-PnpCache {
    try {
        $script:AllPnpEntities = @(Get-CimInstance -ClassName Win32_PnPEntity -ErrorAction Stop)
    } catch {
        $script:AllPnpEntities = @()
    }
    try {
        $script:AllSignedDrivers = @(Get-CimInstance -ClassName Win32_PnPSignedDriver -ErrorAction Stop)
    } catch {
        $script:AllSignedDrivers = @()
    }
    $script:SignedByDeviceId = @{}
    foreach ($sd in @($script:AllSignedDrivers)) {
        $k = ([string]$sd.DeviceID).ToLowerInvariant()
        if (([string]::IsNullOrEmpty($k)) -or ($script:SignedByDeviceId.ContainsKey($k))) { continue }
        $script:SignedByDeviceId[$k] = $sd
    }
}

function Get-SignedDriverForDeviceId {
    param([string]$DeviceId)
    $k = ([string]$DeviceId).ToLowerInvariant()
    if ($script:SignedByDeviceId.ContainsKey($k)) {
        return $script:SignedByDeviceId[$k]
    }
    return $null
}

function Get-ServiceRuntimeInfo {
    param([string]$Name)
    $start = -1
    $svcKey = 'HKLM:\SYSTEM\CurrentControlSet\Services\' + $Name
    $startInfo = Get-RegValueInfo -Path $svcKey -Name 'Start'
    if ($startInfo.Exists) {
        try { $start = [int]$startInfo.Value } catch { $start = -1 }
    }
    $status = 'NotFound'
    try {
        $s = Get-Service -Name $Name -ErrorAction SilentlyContinue
        if ($null -ne $s) { $status = [string]$s.Status }
    } catch {
    }
    if (($status -eq 'NotFound') -and ($start -ge 0)) { $status = 'Unknown' }

    $startMode = 'Unknown'
    if ($start -eq 0) { $startMode = 'Boot' }
    elseif ($start -eq 1) { $startMode = 'System' }
    elseif ($start -eq 2) { $startMode = 'Automatic' }
    elseif ($start -eq 3) { $startMode = 'Manual' }
    elseif ($start -eq 4) { $startMode = 'Disabled' }

    $result = [PSCustomObject]@{
        Name = $Name
        Exists = ($start -ge 0)
        Start = $start
        StartMode = $startMode
        Status = $status
    }
    return $result
}

function Get-ActivePowerSchemeGuid {
    $info = Get-RegValueInfo -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes' -Name 'ActivePowerScheme'
    if ($info.Exists) {
        return ([string]$info.Value).ToLowerInvariant()
    }
    return ''
}

function Get-CategoryCounts {
    param([int]$CategoryNo)
    $p = 0
    $w = 0
    $f = 0
    foreach ($r in $script:Results) {
        if ([int]$r.CategoryNo -eq $CategoryNo) {
            if ($r.Status -eq 'PASS') { $p++ }
            elseif ($r.Status -eq 'WARN') { $w++ }
            elseif ($r.Status -eq 'FAIL') { $f++ }
        }
    }
    $res = [PSCustomObject]@{ Pass = $p; Warn = $w; Fail = $f; Total = ($p + $w + $f) }
    return $res
}

function Get-StatusFromCounts {
    param($Counts)
    if ($Counts.Fail -gt 0) { return 'FAIL' }
    if ($Counts.Warn -gt 0) { return 'WARN' }
    if ($Counts.Total -gt 0) { return 'PASS' }
    return 'WARN'
}

function Invoke-CoreDriversAudit {
    Write-Section 1 '核心驱动健康'

    $pnpAll = @($script:AllPnpEntities)
    $errorRows = New-Object System.Collections.ArrayList
    foreach ($d in $pnpAll) {
        $code = 0
        try { $code = [int]$d.ConfigManagerErrorCode } catch { $code = 0 }
        $st = [string]$d.Status
        if (($code -ne 0) -or ($st -ieq 'Error')) {
            [void]$errorRows.Add($d)
        }
    }

    if ($errorRows.Count -eq 0) {
        Add-Result 1 'PRESENT_PNP_ERRORS == 0' 'PASS' ('当前在线 PnP 设备 ' + [string]$pnpAll.Count + ' 个，异常 0 个') ''
    } else {
        $parts = New-Object System.Collections.ArrayList
        $shown = 0
        foreach ($e in $errorRows) {
            if ($shown -ge 5) { break }
            [void]$parts.Add([string]$e.Name + '(代码' + [string]$e.ConfigManagerErrorCode + ')')
            $shown++
        }
        Add-Result 1 'PRESENT_PNP_ERRORS == 0' 'FAIL' ('在线 PnP 异常 ' + [string]$errorRows.Count + ' 个: ' + ($parts.ToArray() -join '; ')) '打开设备管理器查看异常设备并重装对应驱动'
    }

    foreach ($spec in $script:DriverSpecs) {
        $specName = [string]$spec.Name
        $expected = [string]$spec.Expected
        $desc = [string]$spec.Desc

        if ([string]$spec.Kind -eq 'Service') {
            $svcPath = 'HKLM:\SYSTEM\CurrentControlSet\Services\WinShengGptGuard'
            $startInfo = Get-RegValueInfo -Path $svcPath -Name 'Start'
            $imgInfo = Get-RegValueInfo -Path $svcPath -Name 'ImagePath'
            $sysPath = 'C:\Windows\System32\drivers\WinShengGptGuard.sys'
            $fileExists = Test-Path -LiteralPath $sysPath
            $verText = ''
            if ($fileExists) {
                try {
                    $vi = (Get-Item -LiteralPath $sysPath).VersionInfo
                    $verText = [string]$vi.FileVersion
                    if ([string]::IsNullOrEmpty($verText)) { $verText = [string]$vi.ProductVersion }
                } catch {
                }
            }
            $startVal = -1
            if ($startInfo.Exists) {
                try { $startVal = [int]$startInfo.Value } catch { $startVal = -1 }
            }
            $upperInfo = Get-RegValueInfo -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e967-e325-11ce-bfc1-08002be10318}' -Name 'UpperFilters'
            $orderOk = $false
            $upperText = '未配置'
            if ($upperInfo.Exists) {
                $arr = @($upperInfo.Value)
                $upperText = ($arr -join ', ')
                $idxGuard = -1
                $idxPart = -1
                for ($i = 0; $i -lt $arr.Count; $i++) {
                    if ([string]$arr[$i] -ieq 'WinShengGptGuard') { $idxGuard = $i }
                    if ([string]$arr[$i] -ieq 'partmgr') { $idxPart = $i }
                }
                if (($idxGuard -ge 0) -and (($idxPart -lt 0) -or ($idxGuard -lt $idxPart))) { $orderOk = $true }
            }
            if ((-not $startInfo.Exists) -or (-not $fileExists)) {
                Add-Result 1 '驱动 WinShengGptGuard' 'FAIL' ('boot-start 服务或驱动文件缺失 | Service=' + [string]$startInfo.Exists + ' | sys=' + [string]$fileExists) '重新部署 WinShengGptGuard 并确认 UpperFilters 位于 partmgr 之前'
            } elseif ($startVal -ne 0) {
                Add-Result 1 '驱动 WinShengGptGuard' 'WARN' ('服务 Start=' + [string]$startVal + '（期望 0 = Boot）| UpperFilters=' + $upperText) '将 Start 设为 0 并重启'
            } elseif (-not $orderOk) {
                Add-Result 1 '驱动 WinShengGptGuard' 'WARN' ('已加载 v' + $verText + ' | UpperFilters 顺序异常: ' + $upperText) '确保 WinShengGptGuard 严格位于 partmgr 之前'
            } elseif ((-not [string]::IsNullOrEmpty($verText)) -and (-not (Test-VersionAtLeast -Actual $verText -Expected $expected))) {
                Add-Result 1 '驱动 WinShengGptGuard' 'WARN' ('v' + $verText + ' 低于基线 v' + $expected + ' | UpperFilters=' + $upperText) '更新 WinShengGptGuard.sys'
            } else {
                Add-Result 1 '驱动 WinShengGptGuard' 'PASS' ('boot-start 正常 | v' + $verText + ' | ImagePath=' + [string]$imgInfo.Value + ' | UpperFilters=' + $upperText) ''
            }
            continue
        }

        $matched = New-Object System.Collections.ArrayList
        foreach ($d in $pnpAll) {
            $isMatch = $false
            if (([string]$d.Service) -ieq $specName) { $isMatch = $true }
            if (-not $isMatch) {
                foreach ($pat in @($spec.Patterns)) {
                    if (([string]$d.PNPDeviceID) -like ([string]$pat)) { $isMatch = $true; break }
                }
            }
            if ($isMatch) { [void]$matched.Add($d) }
        }

        if ($matched.Count -eq 0) {
            Add-Result 1 ('驱动 ' + $specName) 'FAIL' ('未检测到 ' + $desc + ' 设备/服务（服务名 ' + $specName + '）') '重新安装对应离线驱动包并重启'
            continue
        }

        $badCount = 0
        $firstName = ''
        $verText = ''
        foreach ($m in $matched) {
            $c = 0
            try { $c = [int]$m.ConfigManagerErrorCode } catch { $c = 0 }
            if (($c -ne 0) -or (([string]$m.Status) -ieq 'Error')) { $badCount++ }
            if ([string]::IsNullOrEmpty($firstName)) { $firstName = [string]$m.Name }
            if ([string]::IsNullOrEmpty($verText)) {
                $sd = Get-SignedDriverForDeviceId -DeviceId ([string]$m.PNPDeviceID)
                if ($null -ne $sd) {
                    $dv = [string]$sd.DriverVersion
                    if (-not [string]::IsNullOrEmpty($dv)) { $verText = $dv }
                }
            }
        }

        if ($badCount -gt 0) {
            Add-Result 1 ('驱动 ' + $specName) 'FAIL' ('设备异常 ' + [string]$badCount + '/' + [string]$matched.Count + ' | ' + $firstName) '检查设备管理器错误代码并重装驱动'
            continue
        }
        if ([string]::IsNullOrEmpty($verText)) {
            Add-Result 1 ('驱动 ' + $specName) 'WARN' ('设备在线 ' + [string]$matched.Count + ' 个 | ' + $firstName + ' | 无法读取驱动版本') '确认 Win32_PnPSignedDriver 可用并以管理员身份运行'
            continue
        }

        $parts = @(Get-VersionParts -Text $verText)
        if ($parts.Count -lt 4) {
            Add-Result 1 ('驱动 ' + $specName) 'WARN' ('版本无法解析: ' + $verText + ' | 基线 v' + $expected) '重新安装最新驱动包'
        } elseif (Test-VersionAtLeast -Actual $verText -Expected $expected) {
            Add-Result 1 ('驱动 ' + $specName) 'PASS' ('v' + $verText + ' >= 基线 v' + $expected + ' | 实例 ' + [string]$matched.Count + ' 个 | 无 PnP 错误') ''
        } else {
            Add-Result 1 ('驱动 ' + $specName) 'WARN' ('v' + $verText + ' 低于基线 v' + $expected + ' | 实例 ' + [string]$matched.Count + ' 个') '部署最新离线驱动包'
        }
    }
}

function Invoke-GpuPerfInvariantsAudit {
    Write-Section 2 '显卡与性能安全不变量'

    $ifpc = Get-RegValueInfo -Path $script:RegAdrenoParams -Name 'EnableRuntimeIfpc'
    if (-not $ifpc.Exists) {
        Add-Result 2 'Adreno750 EnableRuntimeIfpc == 0 (关键安全门)' 'PASS' '未设置该值（默认 0 = 关闭 Runtime IFPC，安全）' ''
    } else {
        $v = Get-NumberOrNull $ifpc.Value
        if ($null -eq $v) {
            Add-Result 2 'Adreno750 EnableRuntimeIfpc == 0 (关键安全门)' 'FAIL' ('值类型异常: ' + [string]$ifpc.Value + '（期望 DWORD 0）') '立即删除该值或设为 0 并重启'
        } elseif ($v -eq 0) {
            Add-Result 2 'Adreno750 EnableRuntimeIfpc == 0 (关键安全门)' 'PASS' 'EnableRuntimeIfpc = 0（Runtime IFPC 已关闭，安全）' ''
        } else {
            Add-Result 2 'Adreno750 EnableRuntimeIfpc == 0 (关键安全门)' 'FAIL' ('EnableRuntimeIfpc = ' + [string]$v + '（危险：Runtime IFPC 必须为 0）') '立即设为 0 并重启平板，避免 GPU 稳定性风险'
        }
    }

    $mpo = Get-RegValueInfo -Path $script:RegAdrenoParams -Name 'EnableDpu10Mpo'
    if (-not $mpo.Exists) {
        Add-Result 2 'Adreno750 EnableDpu10Mpo == 1' 'FAIL' '未设置（默认 0 = DPU10 4-plane MPO 关闭）' '将 EnableDpu10Mpo 设为 DWORD 1 后重启'
    } else {
        $v = Get-NumberOrNull $mpo.Value
        if (($null -ne $v) -and ($v -eq 1)) {
            Add-Result 2 'Adreno750 EnableDpu10Mpo == 1' 'PASS' 'EnableDpu10Mpo = 1（DPU10 4-plane MPO 已启用）' ''
        } else {
            Add-Result 2 'Adreno750 EnableDpu10Mpo == 1' 'FAIL' ('EnableDpu10Mpo = ' + [string]$mpo.Value + '（期望 1）') '将 EnableDpu10Mpo 设为 DWORD 1 后重启'
        }
    }

    $perfSvc = Get-ServiceRuntimeInfo -Name 'SM8550Perf'
    if (($perfSvc.Exists) -and ($perfSvc.Status -eq 'Running')) {
        Add-Result 2 'SM8550Perf 服务运行状态' 'PASS' ('状态=' + $perfSvc.Status + ' | 启动类型=' + $perfSvc.StartMode) ''
    } else {
        Add-Result 2 'SM8550Perf 服务运行状态' 'FAIL' ('状态=' + $perfSvc.Status + ' | 启动类型=' + $perfSvc.StartMode + '（服务未运行）') '检查 SM8550Perf 驱动加载日志 C:\Users\Public\sm8550_perf.log'
    }

    $tpInfo = Get-RegValueInfo -Path $script:RegSm8550Params -Name 'ThermalProfile'
    $logPath = 'C:\Users\Public\sm8550_perf.log'
    $logText = '日志不存在'
    if (Test-Path -LiteralPath $logPath) {
        try {
            $lw = (Get-Item -LiteralPath $logPath).LastWriteTime
            $logText = '日志更新 ' + $lw.ToString('MM-dd HH:mm')
        } catch {
        }
    }
    if (-not $tpInfo.Exists) {
        Add-Result 2 'SM8550Perf 热配置 ThermalProfile' 'WARN' ('未设置（默认 0 = 省电/静音）| ' + $logText) '按需由奥创中心或注册表设置 0/1/2'
    } else {
        $tv = Get-NumberOrNull $tpInfo.Value
        $tpName = '未知'
        if ($null -ne $tv) {
            if ($tv -eq 0) { $tpName = '省电/静音' }
            elseif ($tv -eq 1) { $tpName = '均衡' }
            elseif ($tv -eq 2) { $tpName = '性能/Turbo' }
        }
        if (($null -ne $tv) -and ($tv -ge 0) -and ($tv -le 2)) {
            Add-Result 2 'SM8550Perf 热配置 ThermalProfile' 'PASS' ('ThermalProfile = ' + [string]$tv + '（' + $tpName + '）| ' + $logText) ''
        } else {
            Add-Result 2 'SM8550Perf 热配置 ThermalProfile' 'WARN' ('ThermalProfile = ' + [string]$tpInfo.Value + '（超出 0..2）| ' + $logText) '将 ThermalProfile 设为 0/1/2'
        }
    }

    $schemeGuid = ''
    try {
        $pcfg = & powercfg.exe /getactivescheme 2>$null
        $pcfgText = [string]($pcfg -join ' ')
        $m = [regex]::Match($pcfgText, '([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})')
        if ($m.Success) { $schemeGuid = $m.Groups[1].Value.ToLowerInvariant() }
    } catch {
    }
    if ([string]::IsNullOrEmpty($schemeGuid)) {
        Add-Result 2 '电源方案仅 Balanced (S0ix 安全)' 'WARN' '无法读取当前电源方案 GUID' '以管理员身份运行 powercfg /getactivescheme 核对'
    } elseif ($schemeGuid -eq '381b4222-f694-41f0-9685-ff5bb260df2e') {
        Add-Result 2 '电源方案仅 Balanced (S0ix 安全)' 'PASS' ('当前方案 = Balanced (' + $schemeGuid + ')') ''
    } else {
        Add-Result 2 '电源方案仅 Balanced (S0ix 安全)' 'FAIL' ('当前方案 GUID = ' + $schemeGuid + '（期望 Balanced 381b4222-f694-41f0-9685-ff5bb260df2e）') '切回 Balanced 方案，避免 S0ix / 待机异常'
    }
}

function Invoke-PowerSmartChargeAudit {
    Write-Section 3 '电源、快充与原生智能充电'

    $stateExists = Test-Path -LiteralPath $script:RegQcomPowerState
    $usbMwInfo = Get-RegValueInfo -Path $script:RegQcomPowerState -Name 'UsbPowerMw'
    $powerMaxInfo = Get-RegValueInfo -Path $script:RegQcomPowerState -Name 'PowerMaxW'
    $adapterInfo = Get-RegValueInfo -Path $script:RegQcomPowerState -Name 'AdapterType'
    $fastInfo = Get-RegValueInfo -Path $script:RegQcomPowerParams -Name 'EnableFastCharge'

    if ($stateExists -and $usbMwInfo.Exists -and $powerMaxInfo.Exists) {
        Add-Result 3 'QcomPower State 实时供电' 'PASS' ('UsbPowerMw=' + [string]$usbMwInfo.Value + ' mW | PowerMaxW=' + [string]$powerMaxInfo.Value + ' W | AdapterType=' + [string]$adapterInfo.Value) ''
    } else {
        Add-Result 3 'QcomPower State 实时供电' 'FAIL' ('State 键或 UsbPowerMw/PowerMaxW 缺失 | State=' + [string]$stateExists + ' | UsbPowerMw=' + [string]$usbMwInfo.Exists + ' | PowerMaxW=' + [string]$powerMaxInfo.Exists) '确认 QcomPower v2.6.2.0+ 正在运行并等待 2 秒后重试'
    }

    $clEnableInfo = Get-RegValueInfo -Path $script:RegQcomPowerParams -Name 'ChargeLimitEnable'
    $clEnableVal = $null
    if ($clEnableInfo.Exists) { $clEnableVal = Get-NumberOrNull $clEnableInfo.Value }
    if (-not $clEnableInfo.Exists) {
        Add-Result 3 'ChargeLimitEnable 电池健康保护开关' 'WARN' '未配置（默认 0 = 关闭 80% 保护）' '在奥创中心开启 80% 电池健康保护，写入 ChargeLimitEnable=1'
    } elseif (($null -ne $clEnableVal) -and (($clEnableVal -eq 0) -or ($clEnableVal -eq 1))) {
        $clLabel = '关闭'
        if ($clEnableVal -eq 1) { $clLabel = '开启' }
        Add-Result 3 'ChargeLimitEnable 电池健康保护开关' 'PASS' ('ChargeLimitEnable = ' + [string]$clEnableVal + '（' + $clLabel + '）') ''
    } else {
        Add-Result 3 'ChargeLimitEnable 电池健康保护开关' 'WARN' ('ChargeLimitEnable = ' + [string]$clEnableInfo.Value + '（非 0/1）') '设为 DWORD 0 或 1'
    }

    $clPctInfo = Get-RegValueInfo -Path $script:RegQcomPowerState -Name 'ChargeLimitPct'
    $clActiveInfo = Get-RegValueInfo -Path $script:RegQcomPowerState -Name 'ChargeLimitActive'
    $clBypassInfo = Get-RegValueInfo -Path $script:RegQcomPowerState -Name 'ChargeLimitBypassOnce'
    $pctVal = $null
    $activeVal = $null
    if ($clPctInfo.Exists) { $pctVal = Get-NumberOrNull $clPctInfo.Value }
    if ($clActiveInfo.Exists) { $activeVal = Get-NumberOrNull $clActiveInfo.Value }
    if (($null -ne $pctVal) -and ($pctVal -ge 60) -and ($pctVal -le 95) -and ($null -ne $activeVal) -and (($activeVal -eq 0) -or ($activeVal -eq 1))) {
        $activeLabel = '未触发旁路'
        if ($activeVal -eq 1) { $activeLabel = '旁路供电中' }
        Add-Result 3 'ChargeLimitPct / ChargeLimitActive 实时状态' 'PASS' ('ChargeLimitPct=' + [string]$pctVal + '% | ChargeLimitActive=' + [string]$activeVal + '（' + $activeLabel + '）| BypassOnce=' + [string]$clBypassInfo.Value) ''
    } else {
        Add-Result 3 'ChargeLimitPct / ChargeLimitActive 实时状态' 'WARN' ('ChargeLimitPct=' + [string]$clPctInfo.Value + ' (期望 60..95) | ChargeLimitActive=' + [string]$clActiveInfo.Value) '确认 QcomPower State 键已由驱动正常写入'
    }

    $scrInfo = Get-RegValueInfo -Path $script:RegQcomPowerState -Name 'SmartChargeReported'
    $scrVal = $null
    if ($scrInfo.Exists) { $scrVal = Get-NumberOrNull $scrInfo.Value }
    if (($null -ne $scrVal) -and ($scrVal -eq 1)) {
        Add-Result 3 'SmartChargeReported == 1 (原生智能充电)' 'PASS' 'SmartChargeReported = 1（Windows 11 原生智能充电指示已同步）' ''
    } else {
        Add-Result 3 'SmartChargeReported == 1 (原生智能充电)' 'FAIL' ('SmartChargeReported = ' + [string]$scrInfo.Value + '（期望 1）') '确认 ChargeLimitEnable=1 且 QcomPower v2.6.2.0+ 正常轮询'
    }

    $healthStatus = 'WARN'
    $healthText = ''
    try {
        $static = Get-CimInstance -Namespace 'root\wmi' -ClassName 'BatteryStaticData' -ErrorAction Stop | Select-Object -First 1
        $full = Get-CimInstance -Namespace 'root\wmi' -ClassName 'BatteryFullChargedCapacity' -ErrorAction Stop | Select-Object -First 1
        $cycles = @(Get-CimInstance -Namespace 'root\wmi' -ClassName 'BatteryCycleCount' -ErrorAction SilentlyContinue)
        $cycleText = '未知'
        if ($cycles.Count -gt 0) { $cycleText = [string]$cycles[0].CycleCount }
        $designed = 0
        $fullCap = 0
        if ($null -ne $static) {
            try { $designed = [int64]$static.DesignedCapacity } catch { $designed = 0 }
        }
        if ($null -ne $full) {
            try { $fullCap = [int64]$full.FullChargedCapacity } catch { $fullCap = 0 }
        }
        if (($designed -gt 0) -and ($fullCap -gt 0)) {
            $pct = [math]::Round((([double]$fullCap / [double]$designed) * 100.0), 1)
            $healthText = '健康度 ' + [string]$pct + '% | 满充 ' + [string]$fullCap + ' mWh / 设计 ' + [string]$designed + ' mWh | 循环 ' + $cycleText + ' 次'
            if ($pct -ge 80.0) { $healthStatus = 'PASS' }
            elseif ($pct -ge 60.0) { $healthStatus = 'WARN' }
            else { $healthStatus = 'FAIL' }
        } else {
            $healthText = '电池 WMI 容量数据不可用（Designed=' + [string]$designed + ', Full=' + [string]$fullCap + '）'
            $healthStatus = 'WARN'
        }
    } catch {
        $healthText = '无法读取电池健康度: ' + [string]$_.Exception.Message
        $healthStatus = 'WARN'
    }
    Add-Result 3 '电池健康度' $healthStatus $healthText '如健康度低于 80% 建议长期开启 80% 旁路保护'

    if ($fastInfo.Exists) {
        $fv = Get-NumberOrNull $fastInfo.Value
        if (($null -ne $fv) -and ($fv -ge 0) -and ($fv -le 2)) {
            $fl = '自动 27W'
            if ($fv -eq 0) { $fl = '5V 标准' }
            elseif ($fv -eq 2) { $fl = '均衡 18W' }
            Add-Result 3 'EnableFastCharge 快充策略' 'PASS' ('EnableFastCharge = ' + [string]$fv + '（' + $fl + '）') ''
        } else {
            Add-Result 3 'EnableFastCharge 快充策略' 'WARN' ('EnableFastCharge = ' + [string]$fastInfo.Value + '（期望 0/1/2）') '在奥创中心选择快充策略'
        }
    } else {
        Add-Result 3 'EnableFastCharge 快充策略' 'WARN' '未配置（默认 1 = 自动 27W）' ''
    }
}

function Invoke-BankEBankAudit {
    Write-Section 4 '企业网银与 U 盾全链路'

    $usbSub = '2a737441-1930-4402-8d77-b2bebba308a3'
    $usbSet = '48e6b7a6-50f5-4782-a5d4-53bb8f07e226'
    $activeGuid = Get-ActivePowerSchemeGuid
    $acInfo = $null
    $dcInfo = $null
    if (-not [string]::IsNullOrEmpty($activeGuid)) {
        $usbPowerKey = 'HKLM:\SYSTEM\CurrentControlSet\Control\Power\User\PowerSchemes\' + $activeGuid + '\' + $usbSub + '\' + $usbSet
        $acInfo = Get-RegValueInfo -Path $usbPowerKey -Name 'ACSettingIndex'
        $dcInfo = Get-RegValueInfo -Path $usbPowerKey -Name 'DCSettingIndex'
    }
    if (($null -eq $acInfo) -or ($null -eq $dcInfo) -or (-not $acInfo.Exists) -or (-not $dcInfo.Exists)) {
        try {
            $out = & powercfg.exe /q SCHEME_CURRENT $usbSub $usbSet 2>$null
            $joined = [string]($out -join "`n")
            $mAc = [regex]::Match($joined, '(?im)^[^\r\n]*(?:AC|交流)[^\r\n]*?(0x[0-9A-Fa-f]{8})')
            $mDc = [regex]::Match($joined, '(?im)^[^\r\n]*(?:DC|直流)[^\r\n]*?(0x[0-9A-Fa-f]{8})')
            if ($mAc.Success) { $acInfo = [PSCustomObject]@{ Exists = $true; Value = [Convert]::ToInt32($mAc.Groups[1].Value.Substring(2), 16); Kind = 'PowerCfg' } }
            if ($mDc.Success) { $dcInfo = [PSCustomObject]@{ Exists = $true; Value = [Convert]::ToInt32($mDc.Groups[1].Value.Substring(2), 16); Kind = 'PowerCfg' } }
        } catch {
        }
    }
    if (($null -ne $acInfo) -and ($null -ne $dcInfo) -and $acInfo.Exists -and $dcInfo.Exists) {
        $acVal = Get-NumberOrNull $acInfo.Value
        $dcVal = Get-NumberOrNull $dcInfo.Value
        if (($null -ne $acVal) -and ($null -ne $dcVal) -and ($acVal -eq 0) -and ($dcVal -eq 0)) {
            Add-Result 4 'USB 选择性暂停 AC/DC == 0' 'PASS' 'ACSettingIndex=0 | DCSettingIndex=0（U 盾防掉线）' ''
        } else {
            Add-Result 4 'USB 选择性暂停 AC/DC == 0' 'FAIL' ('ACSettingIndex=' + [string]$acVal + ' | DCSettingIndex=' + [string]$dcVal + '（期望均为 0）') '运行 OptimizeBankEBank.ps1 -Apply 关闭 USB 选择性暂停'
        }
    } else {
        Add-Result 4 'USB 选择性暂停 AC/DC == 0' 'WARN' '无法读取当前电源方案的 USB 选择性暂停设置' '运行 powercfg /q 核对或运行 OptimizeBankEBank.ps1 -CheckOnly'
    }

    $hubRows = New-Object System.Collections.ArrayList
    try {
        $mp = @(Get-CimInstance -Namespace 'root\wmi' -ClassName 'MSPower_DeviceEnable' -ErrorAction Stop)
        foreach ($x in $mp) {
            if (([string]$x.InstanceName) -match '(?i)ROOT_HUB30') { [void]$hubRows.Add($x) }
        }
    } catch {
    }
    if ($hubRows.Count -eq 0) {
        Add-Result 4 'USB\ROOT_HUB30 禁止断电' 'WARN' '未找到 MSPower_DeviceEnable 的 ROOT_HUB30 实例' '检查 USB 根集线器驱动与 MSPower_DeviceEnable 设置'
    } else {
        $hubEnabled = 0
        foreach ($h in $hubRows) {
            if ([bool]$h.Enable) { $hubEnabled++ }
        }
        if ($hubEnabled -eq 0) {
            Add-Result 4 'USB\ROOT_HUB30 禁止断电' 'PASS' ('ROOT_HUB30 实例 ' + [string]$hubRows.Count + ' 个，Enable 全部为 False') ''
        } else {
            Add-Result 4 'USB\ROOT_HUB30 禁止断电' 'FAIL' ('ROOT_HUB30 实例 ' + [string]$hubRows.Count + ' 个，其中 ' + [string]$hubEnabled + ' 个允许断电') '运行 OptimizeBankEBank.ps1 -Apply 将 ROOT_HUB30 的 Enable 设为 False'
        }
    }

    $nd = Get-RegValueInfo -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Explorer' -Name 'NoDriveTypeAutoRun'
    if ($nd.Exists) {
        $nv = Get-NumberOrNull $nd.Value
        if (($null -ne $nv) -and ($nv -eq 181)) {
            Add-Result 4 'NoDriveTypeAutoRun == 0xB5' 'PASS' 'NoDriveTypeAutoRun = 0xB5 (181)（屏蔽 U 盾虚拟光驱自动播放）' ''
        } else {
            $hexText = '未知'
            if ($null -ne $nv) { $hexText = '0x' + ([Convert]::ToString([int]$nv, 16).ToUpperInvariant()) }
            Add-Result 4 'NoDriveTypeAutoRun == 0xB5' 'FAIL' ('当前值 = ' + $hexText + '（期望 0xB5 / 181）') '运行 OptimizeBankEBank.ps1 -Apply 写入 NoDriveTypeAutoRun=0xB5'
        }
    } else {
        Add-Result 4 'NoDriveTypeAutoRun == 0xB5' 'FAIL' '未配置 NoDriveTypeAutoRun（期望 DWORD 0xB5）' '运行 OptimizeBankEBank.ps1 -Apply 写入 NoDriveTypeAutoRun=0xB5'
    }

    foreach ($svcName in @('SCardSvr', 'CertPropSvc')) {
        $si = Get-ServiceRuntimeInfo -Name $svcName
        if ($si.Exists -and ($si.StartMode -eq 'Automatic') -and ($si.Status -eq 'Running')) {
            Add-Result 4 ('服务 ' + $svcName + ' Automatic + Running') 'PASS' ('启动类型=' + $si.StartMode + ' | 状态=' + $si.Status) ''
        } else {
            Add-Result 4 ('服务 ' + $svcName + ' Automatic + Running') 'FAIL' ('启动类型=' + $si.StartMode + ' | 状态=' + $si.Status + '（期望 Automatic + Running）') '运行 OptimizeBankEBank.ps1 -Apply 将服务设为自动启动并启动'
        }
    }

    $vcGroups = @(
        @{ Label = 'SysWOW64 (x86) VC++ 2013 运行库'; Dir = 'C:\Windows\SysWOW64' },
        @{ Label = 'System32 (ARM64) VC++ 2013 运行库'; Dir = 'C:\Windows\System32' }
    )
    foreach ($g in $vcGroups) {
        $ok = $true
        $parts = New-Object System.Collections.ArrayList
        foreach ($dll in @('MSVCP120.dll', 'MSVCR120.dll')) {
            $fp = Join-Path ([string]$g.Dir) $dll
            if (-not (Test-Path -LiteralPath $fp)) {
                $ok = $false
                [void]$parts.Add($dll + ': 缺失')
                continue
            }
            $fi = Get-Item -LiteralPath $fp
            $sizeKb = [math]::Round(([double]$fi.Length / 1024.0), 1)
            $sigOk = $false
            try {
                $sig = Get-AuthenticodeSignature -LiteralPath $fp -ErrorAction Stop
                if ([string]$sig.Status -eq 'Valid') { $sigOk = $true }
            } catch {
                $sigOk = $false
            }
            $sigText = '无效'
            if ($sigOk) { $sigText = '有效' }
            if (($fi.Length -le 102400) -or (-not $sigOk)) { $ok = $false }
            [void]$parts.Add($dll + ': ' + [string]$sizeKb + ' KB / 签名 ' + $sigText)
        }
        $vcDetail = ($parts.ToArray() -join ' | ')
        if ($ok) {
            Add-Result 4 ([string]$g.Label) 'PASS' $vcDetail ''
        } else {
            Add-Result 4 ([string]$g.Label) 'FAIL' $vcDetail '重新安装 Microsoft Visual C++ 2013 Redistributable 并确认 DLL 大于 100 KB 且签名有效'
        }
    }

    $ieLevel = Get-RegValueInfo -Path $script:RegEdgePolicy -Name 'InternetExplorerIntegrationLevel'
    $ieList = Get-RegValueInfo -Path $script:RegEdgePolicy -Name 'InternetExplorerIntegrationSiteList'
    $defaultSiteListExists = Test-Path -LiteralPath $script:EdgeSiteListPath
    $siteListPath = ''
    $siteListExists = $false
    if ($ieList.Exists) {
        $siteListPath = [string]$ieList.Value
        if (-not [string]::IsNullOrEmpty($siteListPath)) {
            if (Test-Path -LiteralPath $siteListPath) { $siteListExists = $true }
        }
    }
    $ieLevelVal = $null
    if ($ieLevel.Exists) { $ieLevelVal = Get-NumberOrNull $ieLevel.Value }
    if (($null -ne $ieLevelVal) -and ($ieLevelVal -eq 1) -and $ieList.Exists -and (-not [string]::IsNullOrEmpty($siteListPath)) -and $siteListExists -and $defaultSiteListExists) {
        Add-Result 4 'Edge IE 模式策略与站点清单' 'PASS' ('IntegrationLevel=1 | SiteList=' + $siteListPath + ' | 默认清单存在') ''
    } else {
        Add-Result 4 'Edge IE 模式策略与站点清单' 'WARN' ('IntegrationLevel=' + [string]$ieLevel.Value + ' | SiteList=' + $siteListPath + ' | 默认清单存在=' + [string]$defaultSiteListExists) '运行 OptimizeBankEBank.ps1 -Apply 或复核 IE 模式策略与 edge_ie_sitelist.xml'
    }

    $wlKey = 'HKLM:\SOFTWARE\Policies\Microsoft\Edge\SleepingTabsBlockedForUrls'
    $wlPatterns = @('[*.]abchina.com', '[*.]abchina.com.cn', '[*.]icbc.com.cn', '[*.]psbc.com', '127.0.0.1', 'localhost')
    $wlValues = New-Object System.Collections.ArrayList
    if (Test-Path -LiteralPath $wlKey) {
        try {
            $k = Get-Item -LiteralPath $wlKey -ErrorAction Stop
            foreach ($n in @($k.GetValueNames())) {
                $vv = $k.GetValue($n, $null)
                if ($null -ne $vv) { [void]$wlValues.Add(([string]$vv).Trim()) }
            }
        } catch {
        }
    }
    $missing = New-Object System.Collections.ArrayList
    foreach ($pat in $wlPatterns) {
        $found = $false
        foreach ($vv in $wlValues) {
            if ([string]$vv -ieq $pat) { $found = $true; break }
        }
        if (-not $found) { [void]$missing.Add($pat) }
    }
    if ($missing.Count -eq 0) {
        Add-Result 4 'Edge 休眠标签页白名单 (SleepingTabsBlockedForUrls)' 'PASS' ('6/6 银行白名单已配置（共 ' + [string]$wlValues.Count + ' 条）') ''
    } else {
        Add-Result 4 'Edge 休眠标签页白名单 (SleepingTabsBlockedForUrls)' 'FAIL' ('缺少 ' + [string]$missing.Count + '/6: ' + ($missing.ToArray() -join ', ')) '运行 OptimizeBankEBank.ps1 -Apply 合并银行白名单'
    }

    $layersKey = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers'
    $dpiCount = 0
    $dpiSamples = New-Object System.Collections.ArrayList
    if (Test-Path -LiteralPath $layersKey) {
        try {
            $lk = Get-Item -LiteralPath $layersKey -ErrorAction Stop
            foreach ($n in @($lk.GetValueNames())) {
                $vv = [string]$lk.GetValue($n, $null)
                if (($vv -match '(?i)GDIDPISCALING') -and ($vv -match '(?i)DPIUNAWARE')) {
                    $dpiCount++
                    if ($dpiSamples.Count -lt 3) {
                        try { [void]$dpiSamples.Add([System.IO.Path]::GetFileName($n)) } catch { [void]$dpiSamples.Add($n) }
                    }
                }
            }
        } catch {
        }
    }
    if ($dpiCount -ge 1) {
        Add-Result 4 '银行客户端 DPI 兼容标志 (AppCompatFlags\Layers)' 'PASS' ('已设置 ' + [string]$dpiCount + ' 项 GDIDPISCALING DPIUNAWARE | 示例: ' + ($dpiSamples.ToArray() -join ', ')) ''
    } else {
        Add-Result 4 '银行客户端 DPI 兼容标志 (AppCompatFlags\Layers)' 'WARN' '未发现 GDIDPISCALING DPIUNAWARE 兼容项' '安装网银客户端后运行 OptimizeBankEBank.ps1 -Apply 注册 DPI 兼容标志'
    }

    $ukeyRows = New-Object System.Collections.ArrayList
    foreach ($d in @($script:AllPnpEntities)) {
        $cls = [string]$d.PNPClass
        $uText = [string]$d.Name + ' ' + [string]$d.PNPDeviceID
        if (($cls -match '(?i)SmartCard') -or ($uText -match '(?i)(TENDYRON|FEITIAN|CIDCPSBC|HDZB|SMARTCARD|USBSTOR|U-?KEY|(?<![A-Za-z])FT(?![A-Za-z]))')) {
            [void]$ukeyRows.Add($d)
        }
    }
    if ($ukeyRows.Count -gt 0) {
        $unames = New-Object System.Collections.ArrayList
        foreach ($u in $ukeyRows) {
            if ($unames.Count -lt 4) { [void]$unames.Add([string]$u.Name) }
        }
        Add-Result 4 '已连接 USB 智能卡 / U 盾设备' 'PASS' ('检测到 ' + [string]$ukeyRows.Count + ' 个: ' + ($unames.ToArray() -join '; ')) ''
    } else {
        Add-Result 4 '已连接 USB 智能卡 / U 盾设备' 'WARN' '当前未检测到 USB 智能卡 / U 盾设备' '插入 U 盾后重新运行本体检即可确认'
    }
}

function Invoke-Video4K60Audit {
    Write-Section 5 '4K60 硬件解码与浏览器加速'

    $clsid = $script:QcomIrisClsid
    $sys32Mft = 'C:\Windows\System32\WinQcomIrisMft.dll'
    $wowMft = 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll'

    $nativeFileOk = Test-Path -LiteralPath $sys32Mft
    $nativeKey = 'HKLM:\SOFTWARE\Classes\CLSID\' + $clsid + '\InprocServer32'
    $nativeInfo = Get-RegValueInfo -Path $nativeKey -Name ''
    $nativeThread = Get-RegValueInfo -Path $nativeKey -Name 'ThreadingModel'
    $nativeLeaf = ''
    if ($nativeInfo.Exists) {
        try { $nativeLeaf = [System.IO.Path]::GetFileName(([string]$nativeInfo.Value).Trim('"')) } catch { $nativeLeaf = '' }
    }
    if ($nativeFileOk -and ($nativeLeaf -ieq 'WinQcomIrisMft.dll')) {
        Add-Result 5 'QcomIris ARM64 MFT 文件与 COM 注册' 'PASS' ('System32\WinQcomIrisMft.dll 存在 | InprocServer32=' + [string]$nativeInfo.Value + ' | ThreadingModel=' + [string]$nativeThread.Value) ''
    } else {
        Add-Result 5 'QcomIris ARM64 MFT 文件与 COM 注册' 'FAIL' ('dll=' + [string]$nativeFileOk + ' | InprocServer32=' + [string]$nativeInfo.Value + ' | ThreadingModel=' + [string]$nativeThread.Value) '确认 QcomIris 2.6.9.5 已安装并注册 System32\WinQcomIrisMft.dll'
    }

    $wowFileOk = Test-Path -LiteralPath $wowMft
    $wowKey = 'HKLM:\SOFTWARE\Classes\WOW6432Node\CLSID\' + $clsid + '\InprocServer32'
    $wowInfo = Get-RegValueInfo -Path $wowKey -Name ''
    $wowThread = Get-RegValueInfo -Path $wowKey -Name 'ThreadingModel'
    $wowLeaf = ''
    if ($wowInfo.Exists) {
        try { $wowLeaf = [System.IO.Path]::GetFileName(([string]$wowInfo.Value).Trim('"')) } catch { $wowLeaf = '' }
    }
    if ($wowFileOk -and ($wowLeaf -ieq 'WinQcomIrisMft_x86.dll')) {
        Add-Result 5 'QcomIris WOW64 (x86) MFT 文件与 COM 注册' 'PASS' ('SysWOW64\WinQcomIrisMft_x86.dll 存在 | InprocServer32=' + [string]$wowInfo.Value + ' | ThreadingModel=' + [string]$wowThread.Value) ''
    } else {
        Add-Result 5 'QcomIris WOW64 (x86) MFT 文件与 COM 注册' 'FAIL' ('dll=' + [string]$wowFileOk + ' | InprocServer32=' + [string]$wowInfo.Value + ' | ThreadingModel=' + [string]$wowThread.Value) '确认 QcomIris 已安装 SysWOW64\WinQcomIrisMft_x86.dll 并完成 WOW64 COM 注册'
    }

    $trKey = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\' + $clsid
    $trInfo = Get-RegValueInfo -Path $trKey -Name ''
    $catKey = 'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\Categories\' + $script:QcomIrisCategoryGuid + '\' + $clsid
    $trExists = Test-Path -LiteralPath $trKey
    $catExists = Test-Path -LiteralPath $catKey
    if ($trExists -and $catExists -and $trInfo.Exists) {
        Add-Result 5 'QcomIris Media Foundation 转码器与类别注册' 'PASS' ('Transform=' + [string]$trInfo.Value + ' | 解码器类别已注册') ''
    } else {
        Add-Result 5 'QcomIris Media Foundation 转码器与类别注册' 'FAIL' ('Transform键=' + [string]$trExists + ' | 类别键=' + [string]$catExists + ' | FriendlyName=' + [string]$trInfo.Value) '重新运行 Configure4K60Players.ps1 -Apply 或注册 QcomIris MFT'
    }

    $subtypes = @(
        @{ Name = 'H.264'; Guid = '{34363248-0000-0010-8000-00AA00389B71}' },
        @{ Name = 'HEVC'; Guid = '{43564548-0000-0010-8000-00AA00389B71}' },
        @{ Name = 'VP9'; Guid = '{30395056-0000-0010-8000-00AA00389B71}' },
        @{ Name = 'AV1'; Guid = '{31305641-0000-0010-8000-00AA00389B71}' }
    )
    $views = @(
        'HKLM:\SOFTWARE\Classes\MediaFoundation\Transforms\Preferred',
        'HKLM:\SOFTWARE\Classes\WOW6432Node\MediaFoundation\Transforms\Preferred',
        'HKLM:\SOFTWARE\WOW6432Node\Classes\MediaFoundation\Transforms\Preferred'
    )
    $prefOk = New-Object System.Collections.ArrayList
    $prefMiss = New-Object System.Collections.ArrayList
    foreach ($st in $subtypes) {
        $hit = $false
        foreach ($vw in $views) {
            $pv = Get-RegValueInfo -Path $vw -Name ([string]$st.Guid)
            if ($pv.Exists -and ([string]$pv.Value -match '(?i)7a85501d-3c14-4f90-b217-5348454e4701')) { $hit = $true }
        }
        if ($hit) { [void]$prefOk.Add([string]$st.Name) } else { [void]$prefMiss.Add([string]$st.Name) }
    }
    if ($prefMiss.Count -eq 0) {
        Add-Result 5 'MF 首选解码器指向 QcomIris (H.264/HEVC/VP9/AV1)' 'PASS' ('4/4 已配置: ' + ($prefOk.ToArray() -join ', ')) ''
    } elseif ($prefOk.Count -gt 0) {
        Add-Result 5 'MF 首选解码器指向 QcomIris (H.264/HEVC/VP9/AV1)' 'WARN' ('已配置 ' + [string]$prefOk.Count + '/4: ' + ($prefOk.ToArray() -join ', ') + ' | 缺失: ' + ($prefMiss.ToArray() -join ', ')) '运行 Configure4K60Players.ps1 -Apply 设置 Preferred（受 ACL 拒绝时忽略）'
    } else {
        Add-Result 5 'MF 首选解码器指向 QcomIris (H.264/HEVC/VP9/AV1)' 'WARN' 'MF 首选解码器未指向 QcomIris MFT' '运行 Configure4K60Players.ps1 -Apply 设置 Preferred（受 ACL 拒绝时忽略）'
    }

    $envSpecs = @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ZC', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA')
    $envParts = New-Object System.Collections.ArrayList
    $envBad = 0
    foreach ($nm in $envSpecs) {
        $ei = Get-RegValueInfo -Path $script:RegMachineEnv -Name $nm
        $valText = '<缺失>'
        if ($ei.Exists) { $valText = [string]$ei.Value }
        [void]$envParts.Add($nm + '=' + $valText)
        if ((-not $ei.Exists) -or ($valText -ne '1')) { $envBad++ }
    }
    if ($envBad -eq 0) {
        Add-Result 5 '机器级视频解码环境变量 (IRIS/ZC/AV1)' 'PASS' ($envParts.ToArray() -join ' | ') ''
    } else {
        Add-Result 5 '机器级视频解码环境变量 (IRIS/ZC/AV1)' 'FAIL' (($envParts.ToArray() -join ' | ') + ' | 不匹配 ' + [string]$envBad + ' 项') '确认 Adreno750.inf 环境变量已写入并重启生效'
    }

    $edgeHw = Get-RegValueInfo -Path $script:RegEdgePolicy -Name 'HardwareAccelerationModeEnabled'
    $hwv = $null
    if ($edgeHw.Exists) { $hwv = Get-NumberOrNull $edgeHw.Value }
    if (($null -ne $hwv) -and ($hwv -eq 1)) {
        Add-Result 5 'Edge HardwareAccelerationModeEnabled == 1' 'PASS' 'HardwareAccelerationModeEnabled = 1（Edge 硬件加速已启用）' ''
    } else {
        Add-Result 5 'Edge HardwareAccelerationModeEnabled == 1' 'FAIL' ('HardwareAccelerationModeEnabled = ' + [string]$edgeHw.Value + '（期望 1）') '运行 Configure4K60Players.ps1 -Apply 启用 Edge 硬件加速策略'
    }
}

function Invoke-ControlCenterTripleBootAudit {
    Write-Section 6 '奥创中心 SE 与三系统切换就绪'

    $ccProcs = @()
    try { $ccProcs = @(Get-Process -Name 'CaihongControlCenter' -ErrorAction SilentlyContinue) } catch { $ccProcs = @() }
    $desktopProc = $null
    $sidList = New-Object System.Collections.ArrayList
    foreach ($p in $ccProcs) {
        $sid = -1
        try { $sid = [int]$p.SessionId } catch { $sid = -1 }
        [void]$sidList.Add([string]$sid)
        if (($sid -ge 1) -and ($null -eq $desktopProc)) { $desktopProc = $p }
    }
    if ($null -ne $desktopProc) {
        $memMb = [math]::Round(([double]$desktopProc.WorkingSet64 / 1048576.0), 1)
        Add-Result 6 'CaihongControlCenter.exe 运行中 (Session >= 1)' 'PASS' ('PID=' + [string]$desktopProc.Id + ' | Session=' + [string]$desktopProc.SessionId + ' | 内存=' + [string]$memMb + ' MB') ''
    } else {
        if ($ccProcs.Count -gt 0) {
            Add-Result 6 'CaihongControlCenter.exe 运行中 (Session >= 1)' 'FAIL' ('进程存在但仅在 Session 0 / 异常会话: ' + ($sidList.ToArray() -join ',')) '在当前桌面会话重新启动奥创中心 SE'
        } else {
            Add-Result 6 'CaihongControlCenter.exe 运行中 (Session >= 1)' 'FAIL' '未检测到 CaihongControlCenter 进程' '从开始菜单或计划任务启动 CaihongControlCenter.exe'
        }
    }

    $exePath = $script:ControlCenterExe
    if ($null -ne $desktopProc) {
        try {
            $pp = [string]$desktopProc.Path
            if ((-not [string]::IsNullOrEmpty($pp)) -and (Test-Path -LiteralPath $pp)) { $exePath = $pp }
        } catch {
        }
    }
    if (-not (Test-Path -LiteralPath $exePath)) {
        Add-Result 6 '奥创中心 SE 版本 >= 3.7.4.0' 'FAIL' ('未找到可执行文件: ' + $exePath) '运行 install_control_center.ps1 重新安装'
    } else {
        $ccVer = ''
        try {
            $vi = (Get-Item -LiteralPath $exePath).VersionInfo
            $ccVer = [string]$vi.ProductVersion
            if ([string]::IsNullOrEmpty($ccVer)) { $ccVer = [string]$vi.FileVersion }
        } catch {
        }
        if (([string]::IsNullOrEmpty($ccVer)) -or ($ccVer -match '^0\.0\.0\.0')) {
            try {
                $exeBytes = [System.IO.File]::ReadAllBytes($exePath)
                $u16Text = [System.Text.Encoding]::Unicode.GetString($exeBytes)
                $verMatches = [regex]::Matches($u16Text, '3\.\d+\.\d+\.\d+')
                $bestVer = ''
                foreach ($vm in $verMatches) {
                    if (([string]::IsNullOrEmpty($bestVer)) -or (Test-VersionAtLeast -Actual $vm.Value -Expected $bestVer)) { $bestVer = $vm.Value }
                }
                if (-not [string]::IsNullOrEmpty($bestVer)) { $ccVer = $bestVer + ' (常量扫描)' }
            } catch {
            }
        }
        if ([string]::IsNullOrEmpty($ccVer)) {
            Add-Result 6 '奥创中心 SE 版本 >= 3.7.4.0' 'WARN' ('无法读取版本信息: ' + $exePath) '核验可执行文件版本资源'
        } elseif (Test-VersionAtLeast -Actual $ccVer -Expected $script:ControlCenterMinVersion) {
            Add-Result 6 '奥创中心 SE 版本 >= 3.7.4.0' 'PASS' ('v' + $ccVer + ' (' + $exePath + ')') ''
        } else {
            Add-Result 6 '奥创中心 SE 版本 >= 3.7.4.0' 'WARN' ('v' + $ccVer + ' 低于基线 v' + $script:ControlCenterMinVersion) '运行 install_control_center.ps1 更新到最新版本'
        }
    }

    $imgPath = $script:BootImagePath
    if (-not (Test-Path -LiteralPath $imgPath)) {
        Add-Result 6 'boot329_boot.img 存在且 SHA-256 前缀 50d96b71' 'FAIL' ('未找到镜像: ' + $imgPath) '复制 boot329_boot.img 到 C:\WinCaihong\boot_imgs\'
    } else {
        $fi = Get-Item -LiteralPath $imgPath
        $sizeMb = [math]::Round(([double]$fi.Length / 1048576.0), 1)
        $hash = ''
        try {
            $h = Get-FileHash -LiteralPath $imgPath -Algorithm SHA256 -ErrorAction Stop
            $hash = ([string]$h.Hash).ToLowerInvariant()
        } catch {
            $hash = ''
        }
        if ([string]::IsNullOrEmpty($hash)) {
            Add-Result 6 'boot329_boot.img 存在且 SHA-256 前缀 50d96b71' 'WARN' ('镜像存在 ' + [string]$sizeMb + ' MB，但 SHA-256 计算失败') '检查文件读取权限'
        } elseif ($hash.StartsWith($script:BootImageShaPrefix)) {
            Add-Result 6 'boot329_boot.img 存在且 SHA-256 前缀 50d96b71' 'PASS' ('SHA-256=' + $hash.Substring(0, 16) + '... | 大小 ' + [string]$sizeMb + ' MB') ''
        } else {
            Add-Result 6 'boot329_boot.img 存在且 SHA-256 前缀 50d96b71' 'FAIL' ('SHA-256=' + $hash.Substring(0, 16) + '...（前缀不匹配 ' + $script:BootImageShaPrefix + '）| 大小 ' + [string]$sizeMb + ' MB') '重新拷贝经过校验的 boot329_boot.img，禁止切换 macOS 引导'
        }
    }

    $task = $null
    try { $task = Get-ScheduledTask -TaskName $script:ControlCenterTask -ErrorAction SilentlyContinue } catch { $task = $null }
    if ($null -eq $task) {
        Add-Result 6 '奥创中心自启计划任务已启用' 'FAIL' ('未找到计划任务 ' + $script:ControlCenterTask) '运行 install_control_center.ps1 注册登录自启计划任务'
    } else {
        $taskState = [string]$task.State
        $taskEnabled = $true
        try {
            if ($null -ne $task.Settings) {
                if ($task.Settings.Enabled -eq $false) { $taskEnabled = $false }
            }
        } catch {
        }
        if (($taskState -ne 'Disabled') -and $taskEnabled) {
            Add-Result 6 '奥创中心自启计划任务已启用' 'PASS' ('任务 ' + $script:ControlCenterTask + ' | State=' + $taskState) ''
        } else {
            Add-Result 6 '奥创中心自启计划任务已启用' 'FAIL' ('任务 ' + $script:ControlCenterTask + ' 已禁用 | State=' + $taskState) '启用计划任务 CaihongControlCenter'
        }
    }

    if (Test-Path -LiteralPath $script:BootSwitchExe) {
        Add-Result 6 '三系统切换助手 CaihongBootSwitch.exe' 'PASS' ('已就绪: ' + $script:BootSwitchExe) ''
    } else {
        Add-Result 6 '三系统切换助手 CaihongBootSwitch.exe' 'WARN' ('未找到: ' + $script:BootSwitchExe) '部署 CaihongBootSwitch.exe 以启用一键回 ColorOS / 切 macOS'
    }
}

function Invoke-PeripheralsAudit {
    Write-Section 7 '外设、触控、传感器与音频'

    if (-not (Test-Path -LiteralPath $script:RegPogoState)) {
        Add-Result 7 'CaihongPogo 键盘与霍尔状态' 'WARN' '未找到 CaihongPogo\State 遥测键' '确认 CaihongPogo 驱动正常运行'
    } else {
        $pa = Get-RegValueInfo -Path $script:RegPogoState -Name 'PogoAttached'
        $hc = Get-RegValueInfo -Path $script:RegPogoState -Name 'HallClosed'
        $sm = Get-RegValueInfo -Path $script:RegPogoState -Name 'SlateMode'
        $kb = Get-RegValueInfo -Path $script:RegPogoState -Name 'KeyboardBattery'
        $km = Get-RegValueInfo -Path $script:RegPogoState -Name 'KeyboardMac'
        if ($pa.Exists -and $hc.Exists) {
            $paText = '未吸附'
            if ([string]$pa.Value -eq '1') { $paText = '已吸附' }
            $hcText = '展开'
            if ([string]$hc.Value -eq '1') { $hcText = '合盖' }
            $smText = '否'
            if ([string]$sm.Value -eq '1') { $smText = '是' }
            $kbText = [string]$kb.Value
            if (-not $kb.Exists) { $kbText = '未知' }
            $kmText = [string]$km.Value
            if ((-not $km.Exists) -or [string]::IsNullOrEmpty($kmText)) { $kmText = '未同步' }
            Add-Result 7 'CaihongPogo 键盘与霍尔状态' 'PASS' ('磁吸键盘=' + $paText + ' | 霍尔=' + $hcText + ' | 平板模式=' + $smText + ' | 键盘电量=' + $kbText + ' | MAC=' + $kmText) ''
        } else {
            Add-Result 7 'CaihongPogo 键盘与霍尔状态' 'WARN' 'State 键存在但缺少 PogoAttached/HallClosed 值' '检查 CaihongPogo 驱动上报线程'
        }
    }

    $btDevices = New-Object System.Collections.ArrayList
    $btErrors = 0
    $btRadioName = ''
    foreach ($d in @($script:AllPnpEntities)) {
        $cls = [string]$d.PNPClass
        $nm = [string]$d.Name
        $svc = [string]$d.Service
        if (($cls -ieq 'Bluetooth') -or ($svc -ieq 'QcomBt7850') -or ($nm -match '(?i)bluetooth|蓝牙')) {
            [void]$btDevices.Add($d)
            $c = 0
            try { $c = [int]$d.ConfigManagerErrorCode } catch { $c = 0 }
            if (($c -ne 0) -or (([string]$d.Status) -ieq 'Error')) { $btErrors++ }
            if (([string]::IsNullOrEmpty($btRadioName)) -and (($nm -match '(?i)radio|adapter|无线电|适配器|Qcom') -or ($svc -ieq 'QcomBt7850'))) {
                $btRadioName = $nm
            }
        }
    }
    if (([string]::IsNullOrEmpty($btRadioName)) -and ($btDevices.Count -gt 0)) { $btRadioName = [string]$btDevices[0].Name }
    $bthSvc = Get-ServiceRuntimeInfo -Name 'bthserv'
    if ($btDevices.Count -eq 0) {
        Add-Result 7 '蓝牙无线电状态' 'FAIL' '未检测到蓝牙设备/无线电' '检查 QcomBt7850 驱动与蓝牙服务'
    } elseif ($btErrors -gt 0) {
        Add-Result 7 '蓝牙无线电状态' 'FAIL' ('蓝牙相关设备 ' + [string]$btDevices.Count + ' 个，异常 ' + [string]$btErrors + ' 个 | bthserv=' + $bthSvc.Status) '检查设备管理器蓝牙错误并重装 QcomBt7850'
    } elseif ($bthSvc.Status -eq 'Running') {
        Add-Result 7 '蓝牙无线电状态' 'PASS' ('设备=' + $btRadioName + ' | 蓝牙设备 ' + [string]$btDevices.Count + ' 个 | bthserv=Running') ''
    } else {
        Add-Result 7 '蓝牙无线电状态' 'WARN' ('设备=' + $btRadioName + ' | 蓝牙设备 ' + [string]$btDevices.Count + ' 个 | bthserv=' + $bthSvc.Status) '启动 Bluetooth Support Service (bthserv)'
    }

    $des = Get-ServiceRuntimeInfo -Name 'DisplayEnhancementService'
    if ($des.Status -eq 'Running') {
        Add-Result 7 'DisplayEnhancementService 运行中 (自动亮度)' 'PASS' ('状态=' + $des.Status + ' | 启动类型=' + $des.StartMode) ''
    } else {
        Add-Result 7 'DisplayEnhancementService 运行中 (自动亮度)' 'FAIL' ('状态=' + $des.Status + ' | 启动类型=' + $des.StartMode + '（自动亮度依赖此服务）') '恢复 DisplayEnhancementService 为自动启动并启动，禁止禁用'
    }

    $renderActive = New-Object System.Collections.ArrayList
    $captureActive = New-Object System.Collections.ArrayList
    $friendlyProp = '{a45c254e-df1c-4efd-8020-67d146a850e0},14'
    $descProp = '{a45c254e-df1c-4efd-8020-67d146a850e0},2'
    foreach ($flow in @('Render', 'Capture')) {
        $base = $script:MmAudioBase + '\' + $flow
        if (-not (Test-Path -LiteralPath $base)) { continue }
        foreach ($k in @(Get-ChildItem -LiteralPath $base -ErrorAction SilentlyContinue)) {
            $ep = [string]$k.PSPath
            $stateInfo = Get-RegValueInfo -Path $ep -Name 'DeviceState'
            $stateVal = -1
            if ($stateInfo.Exists) {
                $sv = Get-NumberOrNull $stateInfo.Value
                if ($null -ne $sv) { $stateVal = [int]$sv }
            }
            if ($stateVal -ne 1) { continue }
            $nm = ''
            $propsPath = Join-Path $ep 'Properties'
            $pi1 = Get-RegValueInfo -Path $propsPath -Name $friendlyProp
            if ($pi1.Exists) { $nm = [string]$pi1.Value }
            if ([string]::IsNullOrEmpty($nm)) {
                $pi2 = Get-RegValueInfo -Path $propsPath -Name $descProp
                if ($pi2.Exists) { $nm = [string]$pi2.Value }
            }
            if ([string]::IsNullOrEmpty($nm)) { $nm = [string]$k.PSChildName }
            if ($flow -eq 'Render') { [void]$renderActive.Add($nm) } else { [void]$captureActive.Add($nm) }
        }
    }
    $audiosrv = Get-ServiceRuntimeInfo -Name 'Audiosrv'
    if (($renderActive.Count -ge 1) -and ($captureActive.Count -ge 1) -and ($audiosrv.Status -eq 'Running')) {
        Add-Result 7 '音频终结点与服务状态' 'PASS' ('Render=' + [string]$renderActive.Count + ' (' + [string]$renderActive[0] + ') | Capture=' + [string]$captureActive.Count + ' (' + [string]$captureActive[0] + ') | Audiosrv=Running') ''
    } elseif (($renderActive.Count -ge 1) -or ($captureActive.Count -ge 1)) {
        Add-Result 7 '音频终结点与服务状态' 'WARN' ('Render=' + [string]$renderActive.Count + ' | Capture=' + [string]$captureActive.Count + ' | Audiosrv=' + $audiosrv.Status) '检查缺失的播放/录音终结点与 Audiosrv 服务'
    } else {
        Add-Result 7 '音频终结点与服务状态' 'FAIL' ('无活动音频终结点 | Audiosrv=' + $audiosrv.Status) '检查 CaihongAudio 驱动与 Windows Audio 服务'
    }

    $tsCount = 0
    $tsError = 0
    foreach ($d in @($script:AllPnpEntities)) {
        $svc = [string]$d.Service
        $id = [string]$d.PNPDeviceID
        if (($svc -ieq 'NovatekTouch') -or ($svc -ieq 'QcomSensors') -or ($id -like 'ACPI\NVTK3653*') -or ($id -like 'ACPI\CAIH0008*')) {
            $tsCount++
            $c = 0
            try { $c = [int]$d.ConfigManagerErrorCode } catch { $c = 0 }
            if (($c -ne 0) -or (([string]$d.Status) -ieq 'Error')) { $tsError++ }
        }
    }
    if (($tsCount -ge 2) -and ($tsError -eq 0)) {
        Add-Result 7 '触控与传感器设备在线' 'PASS' ('NovatekTouch + QcomSensors 共 ' + [string]$tsCount + ' 个设备，无错误') ''
    } elseif ($tsCount -ge 1) {
        Add-Result 7 '触控与传感器设备在线' 'WARN' ('设备数=' + [string]$tsCount + ' | 异常=' + [string]$tsError) '确认触控与传感器驱动实例齐全'
    } else {
        Add-Result 7 '触控与传感器设备在线' 'FAIL' '未检测到 NovatekTouch / QcomSensors 设备' '检查对应驱动安装'
    }
}

function Invoke-StabilityAudit {
    Write-Section 8 '系统稳定性体检'

    $since = (Get-Date).AddHours(-24)

    $kpCount = 0
    $kpLatest = ''
    try {
        $kpEvents = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-Kernel-Power'; Id = 41; StartTime = $since } -ErrorAction Stop)
        $kpCount = $kpEvents.Count
        if ($kpCount -gt 0) { $kpLatest = $kpEvents[0].TimeCreated.ToString('MM-dd HH:mm') }
    } catch {
        $kpCount = 0
    }
    if ($kpCount -eq 0) {
        Add-Result 8 '24h 内 Kernel-Power 41 事件' 'PASS' '最近 24 小时无 Kernel-Power 41 事件' ''
    } elseif ($kpCount -le 2) {
        Add-Result 8 '24h 内 Kernel-Power 41 事件' 'WARN' ('最近 24 小时 ' + [string]$kpCount + ' 次 | 最近 ' + $kpLatest) '检查异常断电/重启与 C:\Users\Public\sm8550_sleep.log'
    } else {
        Add-Result 8 '24h 内 Kernel-Power 41 事件' 'FAIL' ('最近 24 小时 ' + [string]$kpCount + ' 次 | 最近 ' + $kpLatest) '高频非正常断电，检查电源管理与 S0ix 睡眠日志'
    }

    $bcCount = 0
    $bcLatest = ''
    try {
        $bcEvents = @(Get-WinEvent -FilterHashtable @{ LogName = 'System'; ProviderName = 'Microsoft-Windows-WER-SystemErrorReporting'; Id = 1001; StartTime = $since } -ErrorAction Stop)
        $bcCount = $bcEvents.Count
        if ($bcCount -gt 0) { $bcLatest = $bcEvents[0].TimeCreated.ToString('MM-dd HH:mm') }
    } catch {
        $bcCount = 0
    }
    if ($bcCount -eq 0) {
        Add-Result 8 '24h 内 BugCheck 蓝屏事件' 'PASS' '最近 24 小时无 BugCheck 事件' ''
    } else {
        Add-Result 8 '24h 内 BugCheck 蓝屏事件' 'FAIL' ('最近 24 小时 BugCheck ' + [string]$bcCount + ' 次 | 最近 ' + $bcLatest) '检查 C:\Windows\Minidump 与 C:\Users\Public\adreno750.log'
    }

    $diskStatus = 'WARN'
    $diskDetail = '无法读取 C: 盘信息'
    try {
        $di = New-Object -TypeName System.IO.DriveInfo -ArgumentList 'C'
        $freeGb = [math]::Round(([double]$di.AvailableFreeSpace / 1073741824.0), 1)
        $totalGb = [math]::Round(([double]$di.TotalSize / 1073741824.0), 1)
        $pctFree = 0.0
        if ($di.TotalSize -gt 0) {
            $pctFree = [math]::Round((([double]$di.AvailableFreeSpace / [double]$di.TotalSize) * 100.0), 1)
        }
        $diskDetail = '可用 ' + [string]$freeGb + ' GB / 总计 ' + [string]$totalGb + ' GB (' + [string]$pctFree + '%)'
        if ($freeGb -ge 10.0) { $diskStatus = 'PASS' }
        elseif ($freeGb -ge 5.0) { $diskStatus = 'WARN' }
        else { $diskStatus = 'FAIL' }
    } catch {
    }
    Add-Result 8 'C: 盘剩余空间' $diskStatus $diskDetail '保持至少 10 GB 可用空间，避免更新与驱动安装失败'

    $tsState = 'Unknown'
    $tsSource = ''
    try {
        $bcd = & bcdedit.exe /enum '{current}' 2>$null
        $bcdText = [string]($bcd -join "`n")
        $m = [regex]::Match($bcdText, '(?im)^\s*testsigning\s+(\S+)')
        if ($m.Success) {
            $tsState = $m.Groups[1].Value.Trim()
            $tsSource = 'bcdedit'
        }
    } catch {
    }
    if ($tsState -eq 'Unknown') {
        $so = Get-RegValueInfo -Path 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name 'SystemStartOptions'
        if ($so.Exists -and ([string]$so.Value -match '(?i)TESTSIGNING')) {
            $tsState = 'Yes'
            $tsSource = 'SystemStartOptions'
        }
    }
    if (($tsState -eq 'Yes') -or ($tsState -eq '是')) {
        Add-Result 8 '测试签名模式 testsigning (WoA 驱动需要 Yes)' 'PASS' ('testsigning = Yes | 来源=' + $tsSource) ''
    } elseif (($tsState -eq 'No') -or ($tsState -eq '否')) {
        Add-Result 8 '测试签名模式 testsigning (WoA 驱动需要 Yes)' 'FAIL' ('testsigning = No（WoA 测试签名驱动可能无法加载）') '确认 BCD testsigning 已开启并重启'
    } else {
        Add-Result 8 '测试签名模式 testsigning (WoA 驱动需要 Yes)' 'WARN' '无法读取 testsigning 状态（可能权限不足）' '以管理员身份运行 bcdedit /enum {current} 核对'
    }
}

$script:HtmlTemplate = @'
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>一加平板 Pro WoA 晨检验收报告</title>
<style>
:root { color-scheme: dark; }
* { box-sizing: border-box; }
body { margin: 0; padding: 0 0 48px 0; background: #0A0B0E; color: #F2F4F8; font-family: "Segoe UI", "Microsoft YaHei UI", "Microsoft YaHei", "PingFang SC", sans-serif; font-size: 14px; line-height: 1.55; }
.topbar { height: 6px; background: linear-gradient(90deg, #E60012 0%, #FF4655 55%, #7A0A12 100%); }
.wrap { max-width: 1180px; margin: 0 auto; padding: 28px 24px 0 24px; }
.hero { display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 16px; background: linear-gradient(135deg, #14161B 0%, #0E1014 100%); border: 1px solid #2A2D35; border-left: 5px solid #E60012; border-radius: 6px; padding: 22px 26px; margin-bottom: 18px; }
.hero h1 { margin: 0 0 6px 0; font-size: 24px; letter-spacing: 1px; color: #FFFFFF; }
.hero .sub { color: #9AA3B2; font-size: 13px; }
.hero .meta { color: #7D8695; font-size: 12px; margin-top: 6px; }
.big-badge { display: inline-block; padding: 10px 22px; border-radius: 4px; font-size: 22px; font-weight: 700; letter-spacing: 2px; border: 1px solid transparent; }
.big-pass { background: rgba(61, 214, 140, 0.12); color: #3DD68C; border-color: rgba(61, 214, 140, 0.45); }
.big-warn { background: rgba(255, 176, 32, 0.12); color: #FFB020; border-color: rgba(255, 176, 32, 0.45); }
.big-fail { background: rgba(255, 70, 85, 0.14); color: #FF4655; border-color: rgba(255, 70, 85, 0.55); }
.cards { display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 14px; margin-bottom: 22px; }
.card { background: #14161B; border: 1px solid #2A2D35; border-top: 3px solid #3A3F4A; border-radius: 6px; padding: 16px 18px; }
.card .k { color: #9AA3B2; font-size: 12px; letter-spacing: 1px; }
.card .v { font-size: 28px; font-weight: 700; margin-top: 4px; color: #FFFFFF; }
.card.c-pass { border-top-color: #3DD68C; }
.card.c-warn { border-top-color: #FFB020; }
.card.c-fail { border-top-color: #FF4655; }
h2.sec { font-size: 16px; color: #FFFFFF; border-left: 4px solid #E60012; padding-left: 10px; margin: 26px 0 12px 0; letter-spacing: 0.5px; }
table { width: 100%; border-collapse: collapse; background: #111318; border: 1px solid #2A2D35; border-radius: 6px; overflow: hidden; }
th { background: #1B1E25; color: #C7CEDA; font-size: 12px; text-align: left; padding: 10px 12px; border-bottom: 1px solid #2A2D35; letter-spacing: 0.5px; white-space: nowrap; }
td { padding: 9px 12px; border-bottom: 1px solid #22252D; vertical-align: top; font-size: 13px; color: #E6EAF0; }
tr:last-child td { border-bottom: none; }
td.num { width: 42px; color: #8B94A3; font-weight: 700; }
td.st { width: 86px; white-space: nowrap; }
.pill { display: inline-block; min-width: 58px; text-align: center; padding: 2px 9px; border-radius: 3px; font-weight: 700; font-size: 12px; letter-spacing: 0.6px; }
.pill.pass { background: rgba(61, 214, 140, 0.14); color: #3DD68C; border: 1px solid rgba(61, 214, 140, 0.45); }
.pill.warn { background: rgba(255, 176, 32, 0.14); color: #FFB020; border: 1px solid rgba(255, 176, 32, 0.45); }
.pill.fail { background: rgba(255, 70, 85, 0.16); color: #FF4655; border: 1px solid rgba(255, 70, 85, 0.55); }
.category { background: #101217; border: 1px solid #262A33; border-radius: 6px; margin-bottom: 16px; overflow: hidden; }
.cat-head { display: flex; align-items: center; justify-content: space-between; gap: 12px; background: #161920; border-bottom: 1px solid #262A33; padding: 12px 16px; }
.cat-head .t { font-size: 15px; font-weight: 700; color: #FFFFFF; }
.cat-head .c { color: #8F98A7; font-size: 12px; margin-left: 10px; font-weight: 400; }
.cat-head.pass { border-left: 4px solid #3DD68C; }
.cat-head.warn { border-left: 4px solid #FFB020; }
.cat-head.fail { border-left: 4px solid #FF4655; }
.category table { border: none; border-radius: 0; }
td.detail { color: #DCE2EB; word-break: break-word; }
td.hint { color: #8F98A7; font-size: 12px; }
.footer { margin-top: 26px; color: #6F7887; font-size: 12px; text-align: center; border-top: 1px solid #22252D; padding-top: 14px; }
@media print {
  body { background: #FFFFFF; color: #111111; }
  .topbar { display: none; }
  .hero, .card, table, .category, .cat-head { background: #FFFFFF; border-color: #CCCCCC; }
  .hero h1, .card .v, .cat-head .t, h2.sec { color: #111111; }
  td { color: #222222; }
}
@media (max-width: 760px) { .cards { grid-template-columns: repeat(2, minmax(0, 1fr)); } }
</style>
</head>
<body>
<div class="topbar"></div>
<div class="wrap">
  <div class="hero">
    <div>
      <h1>一加平板 Pro WoA 晨检验收报告</h1>
      <div class="sub">OPD2404 / caihong / SM8650 · Windows 11 ARM64 只读健康体检</div>
      <div class="meta">生成时间：{{GENERATED}} · 主机：{{HOSTNAME}} · 工具：{{TOOL_VERSION}} · 退出码：{{EXIT_CODE}}</div>
    </div>
    <div><span class="big-badge {{OVERALL_CLASS}}">{{OVERALL_STATUS}}</span></div>
  </div>
  <div class="cards">
    <div class="card"><div class="k">检查总数</div><div class="v">{{TOTAL}}</div></div>
    <div class="card c-pass"><div class="k">PASS 通过</div><div class="v">{{PASS_COUNT}}</div></div>
    <div class="card c-warn"><div class="k">WARN 警告</div><div class="v">{{WARN_COUNT}}</div></div>
    <div class="card c-fail"><div class="k">FAIL 失败</div><div class="v">{{FAIL_COUNT}}</div></div>
  </div>
  <h2 class="sec">八大分类总览</h2>
  <table>
    <thead><tr><th>#</th><th>检查分类</th><th>状态</th><th>PASS</th><th>WARN</th><th>FAIL</th><th>检查项数</th></tr></thead>
    <tbody>
{{CATEGORY_ROWS}}
    </tbody>
  </table>
  <h2 class="sec">详细检查结果</h2>
{{DETAIL_SECTIONS}}
  <div class="footer">由 {{TOOL_VERSION}} 生成 · 100% 只读体检 · 零注册表写入 / 零服务修改 / 零文件改动（仅写出本报告与可选 JSON）</div>
</div>
</body>
</html>
'@

function ConvertTo-HtmlText {
    param($Text)
    if ($null -eq $Text) { return '' }
    return [System.Net.WebUtility]::HtmlEncode([string]$Text)
}

function Get-CssStatusClass {
    param([string]$Status)
    if ($Status -eq 'PASS') { return 'pass' }
    if ($Status -eq 'FAIL') { return 'fail' }
    return 'warn'
}

function Build-CategoryRowsHtml {
    $sb = New-Object System.Text.StringBuilder
    foreach ($cat in $script:Categories) {
        $cnt = Get-CategoryCounts -CategoryNo ([int]$cat.No)
        $st = Get-StatusFromCounts -Counts $cnt
        $cls = Get-CssStatusClass -Status $st
        [void]$sb.AppendLine('    <tr>')
        [void]$sb.AppendLine('      <td class="num">' + [string]$cat.No + '</td>')
        [void]$sb.AppendLine('      <td>' + (ConvertTo-HtmlText $cat.Title) + '</td>')
        [void]$sb.AppendLine('      <td class="st"><span class="pill ' + $cls + '">' + $st + '</span></td>')
        [void]$sb.AppendLine('      <td>' + [string]$cnt.Pass + '</td>')
        [void]$sb.AppendLine('      <td>' + [string]$cnt.Warn + '</td>')
        [void]$sb.AppendLine('      <td>' + [string]$cnt.Fail + '</td>')
        [void]$sb.AppendLine('      <td>' + [string]$cnt.Total + '</td>')
        [void]$sb.AppendLine('    </tr>')
    }
    return $sb.ToString()
}

function Build-DetailSectionsHtml {
    $sb = New-Object System.Text.StringBuilder
    foreach ($cat in $script:Categories) {
        $cnt = Get-CategoryCounts -CategoryNo ([int]$cat.No)
        $st = Get-StatusFromCounts -Counts $cnt
        $cls = Get-CssStatusClass -Status $st
        [void]$sb.AppendLine('  <section class="category">')
        [void]$sb.AppendLine('    <div class="cat-head ' + $cls + '">')
        [void]$sb.AppendLine('      <div class="t">[' + [string]$cat.No + '] ' + (ConvertTo-HtmlText $cat.Title) + '<span class="c">PASS ' + [string]$cnt.Pass + ' · WARN ' + [string]$cnt.Warn + ' · FAIL ' + [string]$cnt.Fail + '</span></div>')
        [void]$sb.AppendLine('      <div><span class="pill ' + $cls + '">' + $st + '</span></div>')
        [void]$sb.AppendLine('    </div>')
        [void]$sb.AppendLine('    <table>')
        [void]$sb.AppendLine('      <thead><tr><th>检查项</th><th>状态</th><th>详情</th><th>建议</th></tr></thead>')
        [void]$sb.AppendLine('      <tbody>')
        foreach ($r in $script:Results) {
            if ([int]$r.CategoryNo -ne [int]$cat.No) { continue }
            $rcls = Get-CssStatusClass -Status ([string]$r.Status)
            $hintText = [string]$r.Hint
            if ([string]::IsNullOrEmpty($hintText)) { $hintText = '-' }
            [void]$sb.AppendLine('        <tr>')
            [void]$sb.AppendLine('          <td>' + (ConvertTo-HtmlText $r.Name) + '</td>')
            [void]$sb.AppendLine('          <td class="st"><span class="pill ' + $rcls + '">' + [string]$r.Status + '</span></td>')
            [void]$sb.AppendLine('          <td class="detail">' + (ConvertTo-HtmlText $r.Detail) + '</td>')
            [void]$sb.AppendLine('          <td class="hint">' + (ConvertTo-HtmlText $hintText) + '</td>')
            [void]$sb.AppendLine('        </tr>')
        }
        [void]$sb.AppendLine('      </tbody>')
        [void]$sb.AppendLine('    </table>')
        [void]$sb.AppendLine('  </section>')
    }
    return $sb.ToString()
}

function Build-HtmlReport {
    param(
        $Counts,
        [string]$Overall,
        [int]$ExitCode
    )
    $generated = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
    $hostName = [string]$env:COMPUTERNAME
    if ([string]::IsNullOrEmpty($hostName)) { $hostName = 'UNKNOWN' }
    $bigClass = 'big-pass'
    if ($Overall -eq 'WARN') { $bigClass = 'big-warn' }
    if ($Overall -eq 'FAIL') { $bigClass = 'big-fail' }

    $html = $script:HtmlTemplate
    $html = $html.Replace('{{GENERATED}}', (ConvertTo-HtmlText $generated))
    $html = $html.Replace('{{HOSTNAME}}', (ConvertTo-HtmlText $hostName))
    $html = $html.Replace('{{TOOL_VERSION}}', (ConvertTo-HtmlText ($script:ToolName + ' v' + $script:ToolVersion)))
    $html = $html.Replace('{{EXIT_CODE}}', [string]$ExitCode)
    $html = $html.Replace('{{OVERALL_CLASS}}', $bigClass)
    $html = $html.Replace('{{OVERALL_STATUS}}', (ConvertTo-HtmlText $Overall))
    $html = $html.Replace('{{TOTAL}}', [string]$Counts.Total)
    $html = $html.Replace('{{PASS_COUNT}}', [string]$Counts.Pass)
    $html = $html.Replace('{{WARN_COUNT}}', [string]$Counts.Warn)
    $html = $html.Replace('{{FAIL_COUNT}}', [string]$Counts.Fail)
    $html = $html.Replace('{{CATEGORY_ROWS}}', (Build-CategoryRowsHtml))
    $html = $html.Replace('{{DETAIL_SECTIONS}}', (Build-DetailSectionsHtml))
    return $html
}

function Build-JsonReport {
    param(
        $Counts,
        [string]$Overall,
        [int]$ExitCode
    )
    $cats = New-Object System.Collections.ArrayList
    foreach ($cat in $script:Categories) {
        $cnt = Get-CategoryCounts -CategoryNo ([int]$cat.No)
        $st = Get-StatusFromCounts -Counts $cnt
        [void]$cats.Add([ordered]@{
            No = [int]$cat.No
            Key = [string]$cat.Key
            Title = [string]$cat.Title
            Status = $st
            Pass = $cnt.Pass
            Warn = $cnt.Warn
            Fail = $cnt.Fail
            Total = $cnt.Total
        })
    }
    $rows = New-Object System.Collections.ArrayList
    foreach ($r in $script:Results) {
        [void]$rows.Add([ordered]@{
            CategoryNo = [int]$r.CategoryNo
            Category = [string]$r.Category
            Name = [string]$r.Name
            Status = [string]$r.Status
            Detail = [string]$r.Detail
            Hint = [string]$r.Hint
        })
    }
    $payload = [ordered]@{
        Tool = $script:ToolName
        Version = $script:ToolVersion
        GeneratedAt = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
        ComputerName = [string]$env:COMPUTERNAME
        OverallStatus = $Overall
        Counts = [ordered]@{
            Total = $Counts.Total
            Pass = $Counts.Pass
            Warn = $Counts.Warn
            Fail = $Counts.Fail
        }
        ExitCode = $ExitCode
        Categories = @($cats.ToArray())
        Results = @($rows.ToArray())
    }
    return ($payload | ConvertTo-Json -Depth 6)
}

function Write-ReportTextFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Text,
        [switch]$WithBom
    )
    if ([string]::IsNullOrWhiteSpace($Path)) { return $false }
    $parent = Split-Path -Path $Path -Parent
    if (-not [string]::IsNullOrEmpty($parent)) {
        if (-not (Test-Path -LiteralPath $parent)) {
            [void][System.IO.Directory]::CreateDirectory($parent)
        }
    }
    $enc = $script:Utf8NoBom
    if ($WithBom) { $enc = $script:Utf8Bom }
    [System.IO.File]::WriteAllText($Path, $Text, $enc)
    return $true
}

function Write-ConsoleSummary {
    param(
        $Counts,
        [string]$Overall,
        [int]$ExitCode,
        [string]$HtmlWrittenPath,
        [string]$JsonWrittenPath
    )
    Write-Host ''
    Write-Host ('=' * 84) -ForegroundColor DarkGray
    Write-Host ('一加平板 Pro WoA 晨检验收  |  主机: ' + [string]$env:COMPUTERNAME + '  |  ' + (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')) -ForegroundColor White
    Write-Host ('=' * 84) -ForegroundColor DarkGray
    Write-Host ' 分类                                     PASS   WARN   FAIL   状态' -ForegroundColor Cyan
    Write-Host (' ' + ('-' * 82)) -ForegroundColor DarkGray
    foreach ($cat in $script:Categories) {
        $cnt = Get-CategoryCounts -CategoryNo ([int]$cat.No)
        $st = Get-StatusFromCounts -Counts $cnt
        $color = 'Green'
        if ($st -eq 'WARN') { $color = 'Yellow' }
        if ($st -eq 'FAIL') { $color = 'Red' }
        $row = ' [' + [string]$cat.No + '] ' + [string]$cat.Title
        while ($row.Length -lt 42) { $row = $row + ' ' }
        $row = $row + (' ' + [string]$cnt.Pass).PadLeft(5) + (' ' + [string]$cnt.Warn).PadLeft(7) + (' ' + [string]$cnt.Fail).PadLeft(7) + '   ' + $st
        Write-Host $row -ForegroundColor $color
    }
    Write-Host (' ' + ('-' * 82)) -ForegroundColor DarkGray
    $overallColor = 'Green'
    if ($Overall -eq 'WARN') { $overallColor = 'Yellow' }
    if ($Overall -eq 'FAIL') { $overallColor = 'Red' }
    Write-Host (' 总体结果: ' + $Overall + '  |  总计 ' + [string]$Counts.Total + ' 项  |  PASS ' + [string]$Counts.Pass + '  |  WARN ' + [string]$Counts.Warn + '  |  FAIL ' + [string]$Counts.Fail + '  |  退出码 ' + [string]$ExitCode) -ForegroundColor $overallColor
    if (-not [string]::IsNullOrEmpty($HtmlWrittenPath)) {
        Write-Host (' HTML 报告: ' + $HtmlWrittenPath) -ForegroundColor Gray
    }
    if (-not [string]::IsNullOrEmpty($JsonWrittenPath)) {
        Write-Host (' JSON 导出: ' + $JsonWrittenPath) -ForegroundColor Gray
    }
    Write-Host ('=' * 84) -ForegroundColor DarkGray
}

Initialize-PnpCache

foreach ($cat in $script:Categories) {
    $catNo = [int]$cat.No
    try {
        if ($catNo -eq 1) { Invoke-CoreDriversAudit }
        elseif ($catNo -eq 2) { Invoke-GpuPerfInvariantsAudit }
        elseif ($catNo -eq 3) { Invoke-PowerSmartChargeAudit }
        elseif ($catNo -eq 4) { Invoke-BankEBankAudit }
        elseif ($catNo -eq 5) { Invoke-Video4K60Audit }
        elseif ($catNo -eq 6) { Invoke-ControlCenterTripleBootAudit }
        elseif ($catNo -eq 7) { Invoke-PeripheralsAudit }
        elseif ($catNo -eq 8) { Invoke-StabilityAudit }
    } catch {
        Add-Result $catNo ([string]$cat.Title + ' 检查异常') 'FAIL' ([string]$_.Exception.Message) '查看脚本输出以定位异常'
    }
}

$passCount = 0
$warnCount = 0
$failCount = 0
foreach ($r in $script:Results) {
    if ($r.Status -eq 'PASS') { $passCount++ }
    elseif ($r.Status -eq 'WARN') { $warnCount++ }
    elseif ($r.Status -eq 'FAIL') { $failCount++ }
}
$totalCount = $passCount + $warnCount + $failCount

$overall = 'PASS'
if ($failCount -gt 0) { $overall = 'FAIL' }
elseif ($warnCount -gt 0) { $overall = 'WARN' }
$script:OverallStatus = $overall
$script:ExitCode = 0
if ($failCount -gt 0) { $script:ExitCode = 1 }
$counts = [PSCustomObject]@{ Total = $totalCount; Pass = $passCount; Warn = $warnCount; Fail = $failCount }

$htmlWritten = ''
if (-not $NoHtml) {
    $html = Build-HtmlReport -Counts $counts -Overall $overall -ExitCode $script:ExitCode
    $okHtml = Write-ReportTextFile -Path $ReportPath -Text $html -WithBom
    if ($okHtml) {
        $htmlWritten = $ReportPath
        Write-Host ''
        Write-Host ('[HTML] 报告已写出: ' + $ReportPath) -ForegroundColor Green
    }
}

$jsonWritten = ''
if (-not [string]::IsNullOrEmpty($JsonPath)) {
    $json = Build-JsonReport -Counts $counts -Overall $overall -ExitCode $script:ExitCode
    $okJson = Write-ReportTextFile -Path $JsonPath -Text $json
    if ($okJson) {
        $jsonWritten = $JsonPath
        Write-Host ('[JSON] 导出已写出: ' + $JsonPath) -ForegroundColor Green
    }
}

Write-ConsoleSummary -Counts $counts -Overall $overall -ExitCode $script:ExitCode -HtmlWrittenPath $htmlWritten -JsonWrittenPath $jsonWritten
exit $script:ExitCode
