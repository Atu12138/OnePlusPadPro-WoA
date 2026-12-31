/*
 * qcompower_rate.h - Pure C power-state & charge/discharge rate calculation
 * for QcomPower.sys (Windows battc.sys miniclass ABI).
 *
 * Portable across Windows ARM64 kernel builds and host ASan/UBSan unit tests.
 */
#ifndef QCOMPOWER_RATE_H
#define QCOMPOWER_RATE_H

#include <stdint.h>
#include "winsheng_battmgr_ipc.h"

#define QCOMPWR_BATTERY_UNKNOWN_RATE    ((int32_t)0x80000000U)
#define QCOMPWR_BATTERY_POWER_ON_LINE   0x00000001U
#define QCOMPWR_BATTERY_DISCHARGING     0x00000002U
#define QCOMPWR_BATTERY_CHARGING        0x00000004U
#define QCOMPWR_BATTERY_CRITICAL        0x00000008U

/* Light EMA/median smoothing for battery RateMw: removes 1.5 s gauge jitter while
 * tracking fast charger power changes quickly. Sign changes and >15 W steps bypass. */
static inline int32_t qcompower_smooth_rate(int32_t prev, int32_t raw)
{
    if (raw == QCOMPWR_BATTERY_UNKNOWN_RATE) return raw;
    if (prev == QCOMPWR_BATTERY_UNKNOWN_RATE) return raw;
    if ((prev < 0) != (raw < 0)) return raw;
    int64_t diff = (int64_t)raw - (int64_t)prev;
    if (diff > 15000LL || diff < -15000LL) return raw;
    return prev + (int32_t)(diff / 2);
}

/* v2.6.3.0 smoothed charge/discharge rate filter: same sign-change and >15 W
 * fast-tracking bypasses as qcompower_smooth_rate(), plus a 250 mW deadband
 * against 1.5 s gauge noise and gentler 1/3 tracking while discharging so the
 * Windows taskbar / Control Centre power readout does not jitter. Keeps the
 * original qcompower_smooth_rate() untouched for existing callers/tests. */
static inline int32_t qcompower_smooth_rate_ex(int32_t prev, int32_t raw)
{
    if (raw == QCOMPWR_BATTERY_UNKNOWN_RATE) return raw;
    if (prev == QCOMPWR_BATTERY_UNKNOWN_RATE) return raw;
    if ((prev < 0) != (raw < 0)) return raw;
    int64_t diff = (int64_t)raw - (int64_t)prev;
    if (diff > 15000LL || diff < -15000LL) return raw;
    if (diff > -250LL && diff < 250LL) return prev; /* deadband: < 0.25 W jitter */
    int32_t denom = (raw < 0) ? 3 : 2;              /* slower discharge decay */
    return prev + (int32_t)(diff / denom);
}

static inline void qcompower_compute_ps_and_rate(
    const WINSHENG_BATTMGR_SNAPSHOT *snap,
    uint32_t prev_ps,
    uint32_t pct,
    uint32_t volt_mv,
    uint32_t *out_ps,
    int32_t *out_rate_mw)
{
    int32_t rate_mw = QCOMPWR_BATTERY_UNKNOWN_RATE;
    /* volt_mv is the measured pack voltage: 1S (~3.8-4.4 V) on OPD2404 or
     * 2S-series dual-cell (~7.4-8.8 V). P = Vpack * Ipack is total battery power. */
    if ((snap->ValidMask & WINSHENG_BM_VALID_CURR) &&
        volt_mv >= 2500U && volt_mv <= 10000U) {
        int64_t mw = ((int64_t)volt_mv * (int64_t)snap->CurrentMa) / 1000LL;
        if (mw > 200000LL) mw = 200000LL;
        if (mw < -200000LL) mw = -200000LL;
        rate_mw = (int32_t)mw;
    }

    uint32_t ps = prev_ps;
    if (snap->ValidMask & (WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS)) {
        int usb_online = (snap->ValidMask & WINSHENG_BM_VALID_USB) ? (snap->UsbOnline != 0U)
                       : (snap->BattStatus == WINSHENG_PSY_STATUS_CHARGING ||
                          snap->BattStatus == WINSHENG_PSY_STATUS_FULL);
        if (usb_online) {
            /* A plugged-in tablet can still draw from the battery when the
             * adapter cannot keep up with the system load.  This happens with
             * SDP, CDP and PD sources, so do not limit the check to SDP.  The
             * old SDP-only path reported CHARGING for a net discharge and the
             * defensive clamp below then changed the real power to exactly
             * zero.  That is what made the control centre show 0.0 W. */
            int net_discharge = ((snap->ValidMask & WINSHENG_BM_VALID_CURR) &&
                                 snap->CurrentMa < -50);
            ps = QCOMPWR_BATTERY_POWER_ON_LINE;
            if (net_discharge) {
                /* Keep the online bit and expose the real battery drain. */
                ps |= QCOMPWR_BATTERY_DISCHARGING;
            } else if (snap->ChargeInhibited != 0U) {
                /* Opt-in SM8550 smart_chg (0x70) bypass holding at limit: AC online, not charging */
            } else if (snap->BattStatus == WINSHENG_PSY_STATUS_FULL || pct >= 100U) {
                /* Full on AC/USB: BATTERY_POWER_ON_LINE only */
            } else if (snap->BattStatus == WINSHENG_PSY_STATUS_NOT_CHARGING) {
                /* PMIC explicitly says not charging (top-off / thermal pause / limit) at any SOC */
            } else if (snap->BattStatus == WINSHENG_PSY_STATUS_DISCHARGING) {
                /* PMIC says battery is not taking charge even though VBUS is present */
            } else {
                /* Plugged in and below full: report BATTERY_CHARGING so Windows
                 * shows the charging bolt even under brief high boot/load draw on 5V USB. */
                ps |= QCOMPWR_BATTERY_CHARGING;
            }
        } else {
            ps = QCOMPWR_BATTERY_DISCHARGING;
            if (pct <= 2U || (pct <= 4U && volt_mv >= 2500U && volt_mv < 3400U)) {
                ps |= QCOMPWR_BATTERY_CRITICAL;
            }
        }
    }

    /* Windows Battery Miniclass contract: never report a negative RateMw together with
     * BATTERY_CHARGING (contradictory state confuses Power Manager / Taskbar). Preserve
     * BATTERY_UNKNOWN_RATE (0x80000000) when current telemetry is not present. */
    if ((ps & QCOMPWR_BATTERY_CHARGING) && rate_mw != QCOMPWR_BATTERY_UNKNOWN_RATE && rate_mw < 0) {
        rate_mw = 0;
    }
    if ((ps & QCOMPWR_BATTERY_DISCHARGING) && !(ps & QCOMPWR_BATTERY_CHARGING) &&
        rate_mw != QCOMPWR_BATTERY_UNKNOWN_RATE && rate_mw > 0) {
        rate_mw = 0;
    }

    if (out_ps) *out_ps = ps;
    if (out_rate_mw) *out_rate_mw = rate_mw;
}

/* Bounded slew limiter used for battery capacity/percentage telemetry. */
static inline uint32_t qcompower_slew_u32(uint32_t prev, uint32_t raw, uint32_t max_step)
{
    if (raw > prev) {
        return ((raw - prev) > max_step) ? (prev + max_step) : raw;
    }
    if (prev > raw) {
        return ((prev - raw) > max_step) ? (prev - max_step) : raw;
    }
    return raw;
}

/* BatteryTemperature in tenths Kelvin: legal [2000, 4000], <=5 K change per snapshot. */
static inline uint32_t qcompower_smooth_temp_tk(uint32_t prev_tk, uint32_t raw_tk)
{
    if (raw_tk < 2000U) raw_tk = 2000U;
    if (raw_tk > 4000U) raw_tk = 4000U;
    if (prev_tk < 2000U || prev_tk > 4000U) return raw_tk;
    return qcompower_slew_u32(prev_tk, raw_tk, 50U);
}

#endif /* QCOMPOWER_RATE_H */
