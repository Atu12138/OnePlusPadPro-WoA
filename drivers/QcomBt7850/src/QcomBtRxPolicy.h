/*
 * QcomBtRxPolicy.h - Pure-C UART14 RX fallback timeout & IRQ acknowledgement policy for QcomBt7850.
 *
 * Host unit-testable (zero WDM dependencies).
 */
#ifndef QCOMBT_RX_POLICY_H
#define QCOMBT_RX_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QCOMBT_S_RX_FIFO_WATERMARK_BIT (1U << 26)
#define QCOMBT_S_RX_FIFO_LAST_BIT      (1U << 27)
#define QCOMBT_RX_FIFO_LAST_STATUS_BIT (1U << 31)
/* Bits 0..5 (CMD_DONE/OVERRUN/FAILURE/etc.), 24..25 (RX_FIFO_RD/WR_ERR), 26 (WATERMARK), 27 (LAST) */
#define QCOMBT_S_RX_IRQ_ENABLE_MASK    0x0F00003FU

#define QCOMBT_RECOVERY_WINDOW_100NS   640000ULL   /* 64 ms */
#define QCOMBT_ACTIVE_WINDOW_100NS     20000000ULL /* 2000 ms (keeps BLE HID mice responsive across brief pauses) */
#define QCOMBT_H4_RESYNC_IDLE_100NS    10000000ULL /* 1000 ms */
#define QCOMBT_RX_OVERRUN_RECOVERY_THRESHOLD 8U    /* consecutive RX overrun/write errors -> soft UART RX restart */

/* Time-limited RX watchdog policy (eliminates permanent sticky 100 ms degradation):
 * - Disconnected IRQ: 2 ms tight polling fallback.
 * - Missed-IRQ fast recovery window (64 ms after fallback caught unread FIFO bytes): 2 ms,
 *   automatically restoring normal IRQ-driven waits once the window expires.
 * - Active traffic window (2000 ms after last received byte): 16 ms tight safety guard.
 * - Initial pre-first-IRQ window: 500 ms.
 * - Screen-off idle: 30000 ms (0.03 Hz).
 * - Modern Standby LOW_POWER_EPOCH=1 or device D3 idle: infinite wait (true 0 Hz, IRQ wakes).
 * - Screen-on idle: 1000 ms (strictly < Windows 2-4s HCI command timeout). */
#define QCOMBT_RX_WAIT_INFINITE 0xFFFFFFFFU

static inline uint32_t qcombt_rx_wait_timeout_ms(
    int irq_connected,
    int seen_irq,
    int display_off,
    int low_power_epoch,
    int device_d3,
    uint64_t now_100ns,
    uint64_t active_until_100ns,
    uint64_t fast_until_100ns)
{
    if (!irq_connected) {
        return 2U;
    }
    if (device_d3) {
        return QCOMBT_RX_WAIT_INFINITE;
    }
    if (now_100ns < fast_until_100ns) {
        return 2U;
    }
    if (now_100ns < active_until_100ns) {
        return 16U;
    }
    if (!seen_irq) {
        return 500U;
    }
    if (low_power_epoch) {
        return QCOMBT_RX_WAIT_INFINITE;
    }
    if (display_off) {
        return 30000U;
    }
    return 1000U;
}

static inline int qcombt_should_resync_h4(
    int rx_in_frame,
    uint64_t now_100ns,
    uint64_t last_byte_100ns)
{
    if (!rx_in_frame || last_byte_100ns == 0ULL || now_100ns < last_byte_100ns) {
        return 0;
    }
    return (now_100ns - last_byte_100ns) >= QCOMBT_H4_RESYNC_IDLE_100NS ? 1 : 0;
}

static inline uint32_t qcombt_tx_watermark_words(uint32_t tx_depth)
{
    if (tx_depth >= 16U) {
        return tx_depth / 2U;
    }
    if (tx_depth > 4U) {
        return tx_depth - 4U;
    }
    return 2U;
}

static inline uint32_t qcombt_rx_rfr_watermark_words(uint32_t rx_depth)
{
    /* Deassert RTS/RFR at 3/8 FIFO depth (18/48 words = 72 B occupied, 120 B / 300 us @ 3.2 Mbps
     * headroom left) so concurrent A2DP + BLE HID + Wi-Fi DPC bursts never overrun the GENI RX FIFO. */
    if (rx_depth >= 16U) {
        return (rx_depth * 3U) / 8U;
    }
    if (rx_depth > 4U) {
        return rx_depth - 2U;
    }
    return 2U;
}

/* Bound diagnostics: emit on power-of-two event counts (1,2,4,...,256) and the first 8 warnings,
 * so long A2DP/HID sessions never flood the 64 KB ring log while still keeping failure trends. */
static inline int qcombt_log_should_emit(uint32_t count, uint32_t cap)
{
    if (count == 0U || count > cap) {
        return 0;
    }
    return (count & (count - 1U)) == 0U ? 1 : 0;
}

/* Consecutive RX overrun/write errors above threshold trigger an in-driver UART RX soft restart
 * (stop RX cmd -> flush FIFO -> restart RX with RFR open) so corrupted state never wedges BT. */
static inline int qcombt_should_soft_recover_rx(uint32_t consecutive_errors)
{
    return consecutive_errors >= QCOMBT_RX_OVERRUN_RECOVERY_THRESHOLD ? 1 : 0;
}

/* Acknowledge all captured, handled secondary RX IRQ sources independently of FIFO RX_LAST
 * metadata (matching Linux qcom_geni_serial.c so a latched S_RX_FIFO_LAST when RX_LAST=0
 * never stays pending and triggers an IRQ storm / empty wake loop). */
static inline uint32_t qcombt_rx_irq_clear_mask(uint32_t s_irq_status)
{
    return s_irq_status & QCOMBT_S_RX_IRQ_ENABLE_MASK;
}

#ifdef __cplusplus
}
#endif

#endif /* QCOMBT_RX_POLICY_H */
