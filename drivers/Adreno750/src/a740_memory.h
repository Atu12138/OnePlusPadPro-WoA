#pragma once
/* Firmware-selected LPDDR plan entry for WDDM frequency reporting, not a live measurement.
 * The fixed 4800 MHz -> 9600 MT/s value is only used for display/frequency reporting. */
#define A740_DDR_CLOCK_HZ (4800ULL * 1000000ULL)
/* Display the fixed effective transfer rate through WDDM frequency fields. */
#define A740_DDR_MAX_HZ (A740_DDR_CLOCK_HZ * 2ULL)
/* Fixed WDDM display value. The OC field stays zero. */
#define A740_DDR_REPORTED_HZ A740_DDR_MAX_HZ
/* Peak DDR bandwidth from OPD2404 live.dts qcom,bus-table-ddr top level:
 * 16,500,000 kB/s x 4 channels = 66,000,000 kB/s = 66 GB/s (matches PadA750Dcvs.inc).
 * Previous 76.8 GB/s figure assumed LPDDR5X 9600 MT/s x 64-bit, which overstates the
 * actual 66 GB/s SM8650 DDR bus and misleads DXGI/driver telemetry. */
#define A740_DDR_BUS_TOP_KBPS 16500000ULL
#define A740_DDR_PEAK_BYTES_PER_SEC (A740_DDR_BUS_TOP_KBPS * 4ULL * 1000ULL)
