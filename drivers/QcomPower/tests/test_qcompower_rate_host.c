/*
 * test_qcompower_rate_host.c - Host ASan/UBSan unit tests for QcomPower
 * power-state and net-discharge RateMw handling while an adapter is online.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "qcompower_rate.h"

int main(void) {
    WINSHENG_BATTMGR_SNAPSHOT snap;
    uint32_t ps = 0U;
    int32_t rate = 0;

    /* 1. Plugged in below full with net battery discharge: expose the drain
     *    for every adapter type instead of reporting charging with 0 mW. */
    memset(&snap, 0, sizeof(snap));
    snap.ValidMask  = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR;
    snap.UsbOnline  = 1U;
    snap.BattStatus = WINSHENG_PSY_STATUS_DISCHARGING;
    snap.CurrentMa  = -1500;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_DISCHARGING, 60U, 3890U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_DISCHARGING));
    assert(rate == -5835);

    /* 1b. Replay the measured 3.862 V / -521 mA case from the tablet log.
     *    This was previously exported as 0 mW while USB was online. */
    snap.CurrentMa = -521;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_POWER_ON_LINE, 50U, 3862U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_DISCHARGING));
    assert(rate == -2012);

    /* 2. Plugged in and actively charging with positive current: preserve positive RateMw. */
    snap.BattStatus = WINSHENG_PSY_STATUS_CHARGING;
    snap.CurrentMa  = 3000;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_DISCHARGING, 60U, 4000U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_CHARGING));
    assert(rate == 12000);

    /* 3. Plugged in without WINSHENG_BM_VALID_CURR: preserve BATTERY_UNKNOWN_RATE (0x80000000). */
    snap.ValidMask = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_DISCHARGING, 60U, 4000U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_CHARGING));
    assert(rate == QCOMPWR_BATTERY_UNKNOWN_RATE);

    /* 4. Unplugged discharging: keep negative RateMw untouched. */
    snap.ValidMask  = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR;
    snap.UsbOnline  = 0U;
    snap.BattStatus = WINSHENG_PSY_STATUS_DISCHARGING;
    snap.CurrentMa  = -2000;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_CHARGING, 55U, 3900U, &ps, &rate);
    assert(ps == QCOMPWR_BATTERY_DISCHARGING);
    assert(rate == -7800);

    /* 5. Unplugged critical battery: set BATTERY_CRITICAL and keep negative RateMw. */
    snap.CurrentMa = -1000;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_DISCHARGING, 2U, 3350U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_DISCHARGING | QCOMPWR_BATTERY_CRITICAL));
    assert(rate == -3350);

    /* 6. Full on AC/USB: report BATTERY_POWER_ON_LINE only (no BATTERY_CHARGING). */
    snap.UsbOnline  = 1U;
    snap.BattStatus = WINSHENG_PSY_STATUS_FULL;
    snap.CurrentMa  = 0;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_CHARGING, 100U, 4380U, &ps, &rate);
    assert(ps == QCOMPWR_BATTERY_POWER_ON_LINE);
    assert(rate == 0);

    /* 7. Weak 500 mA SDP computer port with net discharge (< -50 mA). */
    memset(&snap, 0, sizeof(snap));
    snap.ValidMask   = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR;
    snap.UsbOnline   = 1U;
    snap.RealType    = WINSHENG_USB_TYPE_SDP;
    snap.BattStatus  = WINSHENG_PSY_STATUS_CHARGING;
    snap.CurrentMa   = -250;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_DISCHARGING, 60U, 4000U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_DISCHARGING));
    assert(rate == -1000);

    /* 7b. SDP at exact -50 mA boundary (not < -50 mA): still reports charging, clamps rate to 0. */
    snap.CurrentMa = -50;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_DISCHARGING, 60U, 4000U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_CHARGING));
    assert(rate == 0);

    /* 7c. Non-SDP (e.g. CDP / PD) under load must follow the same rule. */
    snap.RealType  = WINSHENG_USB_TYPE_PD;
    snap.CurrentMa = -400;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_DISCHARGING, 60U, 4000U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_DISCHARGING));
    assert(rate == -1600);

    /* 8. Opt-in SM8550 smart_chg (0x70) hardware bypass holding at limit:
     *    report BATTERY_POWER_ON_LINE WITHOUT BATTERY_CHARGING even at 80% SoC. */
    memset(&snap, 0, sizeof(snap));
    snap.ValidMask       = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR | WINSHENG_BM_VALID_SMART_CHG;
    snap.UsbOnline       = 1U;
    snap.RealType        = WINSHENG_USB_TYPE_PD_PPS;
    snap.BattStatus      = WINSHENG_PSY_STATUS_CHARGING;
    snap.CurrentMa       = 0;
    snap.SmartChgRaw     = 2U;
    snap.ChargeInhibited = 1U;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_CHARGING, 80U, 4150U, &ps, &rate);
    assert(ps == QCOMPWR_BATTERY_POWER_ON_LINE);
    assert(rate == 0);

    /* 9. Magnitude saturation clamps (+/-200000 mW). */
    memset(&snap, 0, sizeof(snap));
    snap.ValidMask  = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR;
    snap.UsbOnline  = 1U;
    snap.BattStatus = WINSHENG_PSY_STATUS_CHARGING;
    snap.CurrentMa  = 90000;
    qcompower_compute_ps_and_rate(&snap, 0U, 50U, 4000U, &ps, &rate);
    assert(rate == 200000);
    snap.UsbOnline  = 0U;
    snap.BattStatus = WINSHENG_PSY_STATUS_DISCHARGING;
    snap.CurrentMa  = -90000;
    qcompower_compute_ps_and_rate(&snap, 0U, 50U, 4000U, &ps, &rate);
    assert(rate == -200000);

    /* 10. Dual-cell 2S-series pack voltage: Vpack * Ipack gives total pack power. */
    memset(&snap, 0, sizeof(snap));
    snap.ValidMask  = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR;
    snap.UsbOnline  = 1U;
    snap.BattStatus = WINSHENG_PSY_STATUS_CHARGING;
    snap.CurrentMa  = 3000;
    qcompower_compute_ps_and_rate(&snap, 0U, 50U, 8000U, &ps, &rate);
    assert(ps == (QCOMPWR_BATTERY_POWER_ON_LINE | QCOMPWR_BATTERY_CHARGING));
    assert(rate == 24000);
    snap.UsbOnline  = 0U;
    snap.BattStatus = WINSHENG_PSY_STATUS_DISCHARGING;
    snap.CurrentMa  = -500;
    qcompower_compute_ps_and_rate(&snap, 0U, 50U, 8000U, &ps, &rate);
    assert(ps == QCOMPWR_BATTERY_DISCHARGING);
    assert(rate == -4000);

    /* 11. Implausible voltage (outside 2.5-10 V pack range) must yield UNKNOWN rate. */
    snap.ValidMask = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR;
    snap.UsbOnline = 1U;
    snap.BattStatus = WINSHENG_PSY_STATUS_CHARGING;
    snap.CurrentMa = 1000;
    qcompower_compute_ps_and_rate(&snap, 0U, 50U, 1200U, &ps, &rate);
    assert(rate == QCOMPWR_BATTERY_UNKNOWN_RATE);

    /* 12. Contradictory positive rate while DISCHARGING is clamped to 0. */
    snap.UsbOnline = 0U;
    snap.BattStatus = WINSHENG_PSY_STATUS_DISCHARGING;
    snap.CurrentMa = 200;
    qcompower_compute_ps_and_rate(&snap, 0U, 50U, 4000U, &ps, &rate);
    assert(ps == QCOMPWR_BATTERY_DISCHARGING);
    assert(rate == 0);

    /* 13. Rate smoothing: half-step EMA within 15 W, bypass on sign change / large step / unknown. */
    assert(qcompower_smooth_rate(10000, 12000) == 11000);
    assert(qcompower_smooth_rate(-5000, -4000) == -4500);
    assert(qcompower_smooth_rate(-5000, 4000) == 4000);
    assert(qcompower_smooth_rate(10000, 30000) == 30000);
    assert(qcompower_smooth_rate(10000, QCOMPWR_BATTERY_UNKNOWN_RATE) == QCOMPWR_BATTERY_UNKNOWN_RATE);
    assert(qcompower_smooth_rate(QCOMPWR_BATTERY_UNKNOWN_RATE, 7000) == 7000);

    /* 13b. v2.6.3.0 extended smoothing: 250 mW deadband + gentler discharge rate. */
    assert(qcompower_smooth_rate_ex(10000, 10100) == 10000);   /* < 0.25 W jitter ignored */
    assert(qcompower_smooth_rate_ex(-5000, -5100) == -5000);
    assert(qcompower_smooth_rate_ex(10000, 10500) == 10250);   /* charge: 1/2 step */
    assert(qcompower_smooth_rate_ex(-5000, -5900) == -5300);   /* discharge: 1/3 step */
    assert(qcompower_smooth_rate_ex(-5000, 4000) == 4000);     /* sign-change bypass */
    assert(qcompower_smooth_rate_ex(10000, 30000) == 30000);   /* >15 W bypass */
    assert(qcompower_smooth_rate_ex(10000, QCOMPWR_BATTERY_UNKNOWN_RATE) == QCOMPWR_BATTERY_UNKNOWN_RATE);
    assert(qcompower_smooth_rate_ex(QCOMPWR_BATTERY_UNKNOWN_RATE, -7000) == -7000);

    /* 14. PMIC explicitly NOT_CHARGING below 98% (thermal pause / smart charge) must not stay CHARGING. */
    memset(&snap, 0, sizeof(snap));
    snap.ValidMask  = WINSHENG_BM_VALID_USB | WINSHENG_BM_VALID_STATUS | WINSHENG_BM_VALID_CURR;
    snap.UsbOnline  = 1U;
    snap.BattStatus = WINSHENG_PSY_STATUS_NOT_CHARGING;
    snap.CurrentMa  = 0;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_CHARGING, 80U, 4000U, &ps, &rate);
    assert(ps == QCOMPWR_BATTERY_POWER_ON_LINE);
    assert(rate == 0);
    snap.BattStatus = WINSHENG_PSY_STATUS_DISCHARGING;
    qcompower_compute_ps_and_rate(&snap, QCOMPWR_BATTERY_CHARGING, 80U, 4000U, &ps, &rate);
    assert(ps == QCOMPWR_BATTERY_POWER_ON_LINE);
    assert(rate == 0);

    /* 15. Telemetry slew limiters: percent/remaining and battery temperature stay legal. */
    assert(qcompower_slew_u32(50U, 90U, 4U) == 54U);
    assert(qcompower_slew_u32(90U, 10U, 4U) == 86U);
    assert(qcompower_slew_u32(50U, 52U, 4U) == 52U);
    assert(qcompower_smooth_temp_tk(2982U, 3600U) == 3032U);
    assert(qcompower_smooth_temp_tk(2982U, 1000U) == 2932U);
    assert(qcompower_smooth_temp_tk(0U, 9999U) == 4000U);
    assert(qcompower_smooth_temp_tk(2982U, 0U) == 2932U);

    printf("PASS: test_qcompower_rate_host (online net-discharge + smart_chg inhibit + 2S dual-cell + smoothing + RateMw)\n");
    return 0;
}
