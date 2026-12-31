# OnePlus Pad Pro (`caihong` / `OPD2404`) 实机硬件规格与适配档案

本文档所有硬件地址、中断号、内存区间及分区偏移均提取自国行 **OnePlus Pad Pro (`OPD2404` / `OP5D77L1`, 16 GB RAM, 512 GB UFS, `OPD2404_16.0.5.1201(CN01)`, Android 16)** 真机实时 `live.dtb`、`/proc/iomem` 及 `/sys` 节点。

## 1. 核心平台与 CPU / 缓存拓扑

| 项目 | 参数 |
| :--- | :--- |
| 机型 / 代号 | OnePlus Pad Pro (`OPD2404` / `OP5D77L1` / `caihong`) |
| SoC | Qualcomm Snapdragon 8 Gen 3 (`SM8650` / `pineapple` / `Lanai`) |
| CPU 拓扑 (4-Cluster, 2+3+2+1) | Cluster 0: `CPU0..1` (2× Cortex-A520, MPIDR `0x000..0x100`, 最高 2265.6 MHz)<br>Cluster 1: `CPU2..4` (3× Cortex-A720, MPIDR `0x200..0x400`, 最高 3148.8 MHz)<br>Cluster 2: `CPU5..6` (2× Cortex-A720, MPIDR `0x500..0x600`, 最高 2956.8 MHz)<br>Cluster 3: `CPU7` (1× Cortex-X4, MPIDR `0x700`, 最高 3052.8 MHz) |
| EPSS 频率域 | 4 域：`0x17D91000`, `0x17D92000`, `0x17D93000`, `0x17D94000` (DCVSH SPI `0x1E`, `0x1F`, `0x13`, `0x2E2`) |
| TSENS 温控 | `0x0C222000` / `0x0C228000` (`tsens0..2`) |
| GICv3 | `GICD = 0x17100000` (64K), `GICR = 0x17180000` (2M, stride `0x40000`), `ITS = 0x17140000` (128K) |
| Generic Timer | Arch Timer 19.2 MHz (`0x124F800`), PPI 13/14/11/12 → GSIV `0x1D`/`0x1E`/`0x1B`/`0x1A`; `memtimer = 0x17420000`, Frame0 `0x17421000`/`0x17422000`, GSIV `0x28`/`0x26` |
| APPS SMMU | `qcom,qsmmu-v500` @ `0x15000000` (size `0x100000`), TCU `0x151FE000` |

## 2. 内存与帧缓冲布局 (16 GB SKU)

* **UEFI FD**：`0xA7100000` (size `0x00400000` = 4 MiB)
* **UEFI Stack**：`0xA760D000` (size `0x40000`)
* **UEFI Ring Log Buffer**：`0xA7605000` (size `0x8000`)
* **Display Continuous Splash (`Display_Reserved`)**：`0xD5100000 .. 0xD7C00000` (size `0x02B00000`), 3000 × 2120 × 32bpp
* **关键保留区（严禁暴露给 OS 作为普通 RAM）**：
  * `0x80000000 .. 0x81200000` (`gunyah_hyp` + `cpusys_vm`)
  * `0x81A00000 .. 0x81F20000` (`xbl_aop` / `cmd_db` / `smem @ 0x81D00000` / `adsp_mhi`)
  * `0x824A0000 .. 0x82800000` (`pvmfw` / `global_sync` / `tz_stat`)
  * `0x86B00000 .. 0xA3180000` (`mpss_dsm` / `PIL_Reserved` / `adsp` / `cdsp` / `video` / `camera`)
  * `0xA4F00000 .. 0xA4F08000` (`device_info_mem`)
  * `0xD4E23000 .. 0xD8800000` (`hwfence` / `splash_region` / `tz_merged`)
  * `0xD8800000 .. 0xE1BB0000` (`TZApps_Reserved`)
  * `0xF3800000 .. 0xFC800000` (`trust_ui_vm` + `oem_vm`)
  * `0xFF800000 .. 0xFFE00000` (`llcc_lpi`)
* **高地址可用 RAM Banks**：
  * `0x880000000 .. 0x8AF700000` (~759 MiB)
  * `0x8B0000000 .. 0x8B5F00000` (~95 MiB)
  * `0x8C0000000 .. 0xC00000000` (13 GiB)

## 3. 关键外设与总线拓扑

| 子系统 | 硬件芯片 / 节点 | 基址 / 总线 | 中断 / SMMU SID / 备注 |
| :--- | :--- | :--- | :--- |
| **UFS 存储** | `ufshc@1d84000` | `0x01D84000` (size `0x3000`), PHY `0x01D80000`, ICE `0x01D88000` | SPI `0x109` → GSIV `0x129`; SID `0x0060`; 4K 逻辑块; `misc` 分区在 LUN0 `sda3` 4K LBA **`8200`** |
| **显示面板** | CSOT NT36532 Dual-DSI DSC 144Hz (`mdss_mdp@ae00000`) | MDSS `0x0AE00000`, DISP_CC `0x0AF00000`, 背光双 KTZ8866 (`i2c-12/14 @ 0x11`) | 3000×2120, Display SIDs `0x1C00/1C01/1C03/1C04/1C06/2801/2C01` |
| **GPU** | Adreno 750v2 (`gen7-9-1`, chipid `0x43051401`) | KGSL `0x03D00000`, GMU `0x03D68000`, KGSL-SMMU `0x03DA0000` | KGSL SPI `0x12C` → GSIV `0x14C`; GMU HFI/IRQ SPI `0x130`/`0x131` |
| **USB-C** | `usb@a600000` / `dwc3@a600000` | `0x0A600000`, eUSB2 PHY `0x088E3000` | DWC3 SPI `0x85` → GSIV `0xA5`; PWR SPI `0x82` → GSIV `0xA2`; SID `0x0040` |
| **Wi-Fi / BT** | **Qualcomm WCN7850** (`PCI 17CB:1107`) | PCIe0 PARF `0x01C00000`, PHY `0x01C06000`, DBI `0x60000000`, CFG `0x60100000`, MEM `0x60300000..0x63FFFFFF` | INT A..D SPI `0x95..0x98` → GSIV `0xB5..0xB8`; SIDs `0x1400`/`0x1401` |
| **触控与手写笔** | **Novatek NT36532** (`spi0.0`, `novatek,nf_nt36532`) | QUP1 SE4 `spi@00A90000` | SPI IRQ `0x165` → GSIV `0x185`; TLMM IRQ GPIO `162 (0xA2)`, Reset GPIO `161 (0xA1)`, CS GPIO `51 (0x33)`; 16384 级压感 |
| **磁吸键盘** | `tinno,pogo_keyboard` | `ttyHS5` UART + Pogo Wakeup GPIO | `uart-tx-en-gpio = 14 (0x0E)`, `uart-wake-gpio = 137 (0x89)`, 触控板范围 `2764×1630` (独立协议，非 Nanosic) |
| **音频** | WCD939x (`i2c-13 @ 0x0e`) + 6× `aw882xx_smartpa` (`i2c-4/7 @ 0x34/35/37`) | ADSP AudioReach + I2C4/7/13 | 6 扬声器系统 |
| **PMIC / 重启** | SPMI Arbiter v7 (`0x0C400000` / `0x0C42D000` / `0x0C440000` / `0x0C500000`) | SDAM0 `0x71:0x48` (`restart@48`, bits `7:1`), SDAM2 `0x85` | 与 `BootResetCore.h` 寄存器协议兼容 |
| **充电管理** | `sc8547a` (`i2c-9 @ 0x6f`) + `slave_vphy_sc8547` (`i2c-8 @ 0x6f`) + `cps8601` (`i2c-10 @ 0x41`) | Geni-I2C | 9510 mAh 电池 |
| **TLMM** | `pineapple-pinctrl` @ `0x0F000000` (size `0x1000000`) | Summary IRQ SPI `0xD0` → GSIV `0xF0` | 与 SM8550 相同 |
