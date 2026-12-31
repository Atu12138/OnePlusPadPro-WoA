/*
 * test_qcompower_s0ix_ramp_host.c - v2.6.3.0 host ASan+UBSan tests:
 *   A) S0ix/D0 resume & USB replug Smart Charging re-assert logic
 *      (BatteryClassUpdateData flag contract, IRP_MN_SET_POWER resume filter,
 *       USB plug/unplug edge, failure retry semantics).
 *   B) 45W/65W/67W-class PD/PPS 9V ramp policy:
 *      - 45W stable 9V (>= 8.1 V, zero collapse) reaches 3000 mA cleanly
 *      - 67W uses 1000 mA clean ramp steps
 *      - stale 1.5 A USB_CURR_MAX cannot pin AppliedIclMa at 1500 mA
 *      - AICL droop ceiling at 1500 mA recovers only after 12 clean polls,
 *        +250 mA at a time, and any new droop immediately re-latches
 *      - thermal 38 C derate (<= 2000 mA) and 80% hardware bypass (FCC=0,
 *        USB input active) remain strictly preserved.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "qcompower_fc_policy.h"

static void mk_state(QFCP_STATE *st, int32_t sc8547_ready) {
    memset(st, 0, sizeof(*st));
    st->sc8547_ready = sc8547_ready;
}

static void mk_input(QFCP_INPUT *in, uint32_t power_max_w) {
    memset(in, 0, sizeof(*in));
    in->enable_mode = 1;
    in->attach_polls = 3;
    in->temp_x100 = 2500;          /* 25.0 C */
    in->temp_valid = 1;
    in->volt_uv = 4000000;         /* 4.000 V */
    in->volt_valid = 1;
    in->curr_ua = -1500000;
    in->curr_valid = 1;
    in->batt_status = 2;
    in->batt_status_valid = 1;
    in->soc_x100 = 5000;
    in->soc_valid = 1;
    in->vbus_uv = 5000000;
    in->vbus_valid = 1;
    in->usb_curr_max_ua = 5000000;
    in->usb_curr_max_valid = 1;
    in->usb_limit_ua = 500000;
    in->usb_limit_valid = 1;
    in->usb_adap_type = 8;         /* PD_PPS */
    in->usb_adap_valid = 1;
    in->usb_subtype = 0;
    in->usb_subtype_valid = 1;
    in->vbus_collapse = 0;
    in->vbus_collapse_valid = 1;
    in->power_max_w = power_max_w;
    in->charger_enabled = 1;
    in->charger_enabled_valid = 1;
}

static int apply_ok_cb(void *ctx) {
    int *calls = (int *)ctx;
    if (calls) (*calls)++;
    return 1;
}

static void check_bounds(const QFCP_OUT *out) {
    if (out->set_pd_mv != -1)
        assert(out->set_pd_mv == 0 || out->set_pd_mv == 5000 || out->set_pd_mv == 9000);
    if (out->set_icl_ua != -1)
        assert(out->set_icl_ua >= 500000 && out->set_icl_ua <= 3000000);
    if (out->set_fcc_ua != -1)
        assert(out->set_fcc_ua >= 0 && out->set_fcc_ua <= 4000000);
}

static void run_step(QFCP_STATE *st, QFCP_INPUT *in, QFCP_OUT *out) {
    int calls = 0;
    qfcp_step(st, in, out, apply_ok_cb, &calls);
    check_bounds(out);
    if (out->set_icl_ua >= 0) in->usb_limit_ua = (uint32_t)out->set_icl_ua;
}

/* Drive IDLE -> DROP_ICL -> WAIT_9V -> ACTIVE_9V at the given adapter power.
 * Leaves *in at VBUS 9 V and returns the first ACTIVE_9V ICL emitted. */
static int32_t drive_to_active_9v(QFCP_STATE *st, QFCP_INPUT *in, QFCP_OUT *out,
                                  uint32_t power_max_w) {
    int calls = 0;
    qfcp_step(st, in, out, apply_ok_cb, &calls);
    check_bounds(out);
    assert(calls == 1);
    assert(st->hv_stage == FC_HV_DROP_ICL);
    assert(out->set_icl_ua == 500000);
    in->usb_limit_ua = 500000U;

    run_step(st, in, out);
    assert(st->hv_stage == FC_HV_WAIT_9V);
    assert(out->set_pd_mv == 9000);
    assert(st->pd_req_mv == 9000);

    in->vbus_uv = 9000000;
    run_step(st, in, out);
    assert(st->hv_stage == FC_HV_ACTIVE_9V);
    assert(st->mode == FC_MODE_PD_9V);
    assert(out->set_icl_ua > 500000);
    (void)power_max_w;
    return out->set_icl_ua;
}

/* ------------------------------------------------------------------------- */
/* A. Smart Charging S0ix / replug re-assert contract                        */
/* ------------------------------------------------------------------------- */
static void test_smart_charge_reassert_logic(void) {
    /* Flag contract: enable && !bypass_once only. */
    assert(qfcp_smart_charge_flag(1, 0) == 1U);
    assert(qfcp_smart_charge_flag(1, 1) == 0U);
    assert(qfcp_smart_charge_flag(0, 0) == 0U);
    assert(qfcp_smart_charge_flag(0, 1) == 0U);

    /* First report always pushes; unchanged state is edge-suppressed. */
    assert(qfcp_smart_charge_should_push(1, -1, 0) == 1);
    assert(qfcp_smart_charge_should_push(1, 1, 0) == 0);
    /* D0 resume / USB plug-unplug edge re-asserts while armed (want == 1). */
    assert(qfcp_smart_charge_should_push(1, 1, 1) == 1);
    /* Not armed (want == 0, already reported 0): nothing to re-assert. */
    assert(qfcp_smart_charge_should_push(0, 0, 1) == 0);
    /* State changes always push, with or without a force event. */
    assert(qfcp_smart_charge_should_push(0, 1, 0) == 1);
    assert(qfcp_smart_charge_should_push(1, 0, 0) == 1);
    assert(qfcp_smart_charge_should_push(1, 0, 1) == 1);

    /* Failed battc call keeps last_reported stale -> next PASSIVE pass retries. */
    int32_t last_reported = -1;
    assert(qfcp_smart_charge_should_push(1, last_reported, 0) == 1);
    /* simulated BatteryClassUpdateData failure: last_reported unchanged */
    assert(qfcp_smart_charge_should_push(1, last_reported, 0) == 1);
    last_reported = 1; /* retry succeeds */
    assert(qfcp_smart_charge_should_push(1, last_reported, 0) == 0);

    /* USB plug/unplug transition detector (normalizes any non-zero). */
    assert(qfcp_smart_charge_usb_edge(0, 1) == 1);
    assert(qfcp_smart_charge_usb_edge(1, 0) == 1);
    assert(qfcp_smart_charge_usb_edge(1, 1) == 0);
    assert(qfcp_smart_charge_usb_edge(0, 0) == 0);
    assert(qfcp_smart_charge_usb_edge(2, 1) == 0);

    /* IRP_MN_SET_POWER resume detector: minor 0x02; DevicePowerState D0 (1) or
     * SystemPowerState Working (1); D1/D2/D3, wait-wake and other minors reject. */
    assert(qfcp_is_power_resume(0x02, 1, 1) == 1); /* D0 device resume */
    assert(qfcp_is_power_resume(0x02, 0, 1) == 1); /* S0 system resume */
    assert(qfcp_is_power_resume(0x02, 1, 2) == 0); /* D1 */
    assert(qfcp_is_power_resume(0x02, 1, 3) == 0); /* D2 */
    assert(qfcp_is_power_resume(0x02, 1, 4) == 0); /* D3 */
    assert(qfcp_is_power_resume(0x02, 0, 2) == 0); /* Sleeping1 */
    assert(qfcp_is_power_resume(0x00, 1, 1) == 0); /* IRP_MN_WAIT_WAKE */
    assert(qfcp_is_power_resume(0x03, 1, 1) == 0); /* IRP_MN_QUERY_POWER */
    assert(qfcp_is_power_resume(0x02, 2, 1) == 0); /* invalid state type */

    /* End-to-end simulated lifecycle:
     * ChargeLimitEnable=1, BypassOnce=0 -> initial push 1.
     * S0ix wake D0 resume -> forced re-assert (would otherwise be suppressed).
     * Replug edge -> forced re-assert again.
     * BypassOnce=1 -> clear push 0; D0 resume while not armed -> no push.
     * BypassOnce auto-reset on unplug -> push 1 again. */
    int32_t enable = 1, bypass_once = 0;
    int32_t last = -1;
    int32_t force = 0;
    int32_t pushes = 0;

    int32_t want = (int32_t)qfcp_smart_charge_flag(enable, bypass_once);
    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; force = 0; }
    assert(pushes == 1 && last == 1);

    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; }
    assert(pushes == 1); /* periodic worker loop: suppressed */

    /* S0ix D0 resume IRP completes at DISPATCH_LEVEL -> worker force flag */
    force = qfcp_is_power_resume(0x02, 1, 1);
    assert(force == 1);
    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; force = 0; }
    assert(pushes == 2 && last == 1);

    /* USB unplug then replug edges both request a re-assert */
    force = qfcp_smart_charge_usb_edge(1, 0);
    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; force = 0; }
    assert(pushes == 3 && last == 1);
    force = qfcp_smart_charge_usb_edge(0, 1);
    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; force = 0; }
    assert(pushes == 4 && last == 1);

    /* User enables BypassOnce=1 -> want clears to 0 and pushes 0 */
    bypass_once = 1;
    want = (int32_t)qfcp_smart_charge_flag(enable, bypass_once);
    force = 0;
    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; force = 0; }
    assert(pushes == 5 && last == 0 && want == 0);

    /* D0 resume while bypassed (not armed) must not spam battc */
    force = qfcp_is_power_resume(0x02, 1, 1);
    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; force = 0; }
    assert(pushes == 5 && last == 0);

    /* Unplug auto-resets BypassOnce=0 -> want 1 -> push 1 again */
    bypass_once = 0;
    want = (int32_t)qfcp_smart_charge_flag(enable, bypass_once);
    if (qfcp_smart_charge_should_push(want, last, force)) { pushes++; last = want; force = 0; }
    assert(pushes == 6 && last == 1 && want == 1);
}

/* ------------------------------------------------------------------------- */
/* B. 45W/67W PD/PPS ramp + anti-lingering recovery                          */
/* ------------------------------------------------------------------------- */
static void test_45w_stable_ramp_3000(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i, n = 0;
    int32_t vals[12];

    mk_state(&st, 1);
    mk_input(&in, 45U);
    /* Exact stable-VBUS threshold 8.1 V. */
    in.vbus_uv = 5000000;
    (void)drive_to_active_9v(&st, &in, &out, 45U);
    in.vbus_uv = 8100000;
    vals[n++] = out.set_icl_ua;
    for (i = 0; i < 8 && st.applied_icl_ua < 3000000; i++) {
        run_step(&st, &in, &out);
        if (out.set_icl_ua >= 0) vals[n++] = out.set_icl_ua;
    }
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.collapse_ceiling_ua == 0);
    assert(out.boost27_active == 1 || st.target_icl_ua == 3000000);
    assert(n <= 6);
    assert(vals[n - 1] == 3000000);
    /* 45W keeps the proven 500 mA clean ramp. */
    assert(vals[0] == 1000000);
    assert(vals[1] == 1500000);
    assert(vals[2] == 2000000);
    assert(vals[3] == 2500000);
    assert(vals[4] == 3000000);
}

static void test_67w_fast_ramp_and_stale_1a5(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i, n = 0;
    int32_t vals[8];

    /* 67W-class PD/PPS: 1000 mA clean ramp steps 500 -> 1500 -> 2500 -> 3000. */
    mk_state(&st, 1);
    mk_input(&in, 67U);
    vals[n++] = drive_to_active_9v(&st, &in, &out, 67U);
    in.vbus_uv = 8100000;
    for (i = 0; i < 6 && st.applied_icl_ua < 3000000; i++) {
        run_step(&st, &in, &out);
        if (out.set_icl_ua >= 0) vals[n++] = out.set_icl_ua;
    }
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.collapse_ceiling_ua == 0);
    assert(n == 3);
    assert(vals[0] == 1500000);
    assert(vals[1] == 2500000);
    assert(vals[2] == 3000000);
    assert(st.mode == FC_MODE_PD_9V);

    /* 45W adapter whose USB_CURR_MAX prop is a stale 1500 mA default must still
     * ramp via PowerMaxW/9 to 3000 mA instead of lingering at 1500 mA. */
    mk_state(&st, 1);
    mk_input(&in, 45U);
    in.usb_curr_max_ua = 1500000U;
    (void)drive_to_active_9v(&st, &in, &out, 45U);
    in.vbus_uv = 8200000;
    for (i = 0; i < 8; i++) run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.mode == FC_MODE_PD_9V);
}

static void test_1500_ceiling_recovery_and_aicl_relatch(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i, clean;

    /* Walk 3000 -> 1500 mA droop floor with repeated 7.8 V cable droop. */
    mk_state(&st, 1);
    mk_input(&in, 45U);
    (void)drive_to_active_9v(&st, &in, &out, 45U);
    in.vbus_uv = 9000000;
    for (i = 0; i < 8; i++) run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 3000000);

    in.vbus_uv = 7800000;
    for (i = 0; i < 6; i++) run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 1500000);
    assert(st.collapse_ceiling_ua == 1500000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.hv_latched_off == 0);

    /* Stable 8.1 V, zero collapse: first 11 clean polls stay conservatively at
     * the latched floor; the 12th probes +250 mA. */
    in.vbus_uv = 8100000;
    in.vbus_collapse = 0;
    for (clean = 1; clean <= 11; clean++) {
        run_step(&st, &in, &out);
        assert(st.applied_icl_ua == 1500000);
        assert(st.collapse_ceiling_ua == 1500000);
    }
    run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 1750000);
    assert(out.set_icl_ua == 1750000);
    assert(st.collapse_ceiling_ua == 1750000);

    /* Continue clean polls until fully recovered; never exceed 3000 mA. */
    int32_t prev = st.applied_icl_ua;
    for (i = 0; i < 180 && !(st.applied_icl_ua == 3000000 && st.collapse_ceiling_ua == 0); i++) {
        run_step(&st, &in, &out);
        assert(st.applied_icl_ua >= prev);   /* clean recovery is monotonic */
        assert(st.applied_icl_ua <= 3000000);
        assert(st.mode == FC_MODE_PD_9V);
        prev = st.applied_icl_ua;
    }
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.collapse_ceiling_ua == 0);
    assert(st.hv_latched_off == 0);

    /* AICL droop protection preserved: a fresh droop during recovery immediately
     * steps down 250 mA and re-latches a lower ceiling (still stays at 9 V). */
    mk_state(&st, 1);
    mk_input(&in, 45U);
    (void)drive_to_active_9v(&st, &in, &out, 45U);
    in.vbus_uv = 9000000;
    for (i = 0; i < 8; i++) run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 3000000);

    in.vbus_uv = 7800000;
    for (i = 0; i < 4; i++) run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 2000000);
    assert(st.collapse_ceiling_ua == 2000000);

    in.vbus_uv = 8200000;
    for (i = 0; i < 12; i++) run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 2250000);
    assert(st.collapse_ceiling_ua == 2250000);

    /* New droop at 2.25 A: instant 250 mA step-down + ceiling re-latch. */
    in.vbus_uv = 7800000;
    run_step(&st, &in, &out);
    assert(st.applied_icl_ua == 2000000);
    assert(st.collapse_ceiling_ua == 2000000);
    assert(out.set_icl_ua == 2000000);
    assert(out.collapse_flag == 1);
    assert(out.hv_down == 0);
    assert(st.pd_req_mv == 9000);
    assert(st.mode == FC_MODE_PD_9V);
}

static void test_thermal_and_bypass_limits_preserved(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    /* Thermal 38 C hold on a 67W adapter must still derate to <= 2000 mA. */
    mk_state(&st, 1);
    mk_input(&in, 67U);
    (void)drive_to_active_9v(&st, &in, &out, 67U);
    in.temp_x100 = 3900; /* 39.0 C: boost27 hold */
    for (i = 0; i < 6; i++) run_step(&st, &in, &out);
    assert(st.boost27_hold == 1);
    assert(st.target_icl_ua == 2000000);
    assert(st.applied_icl_ua == 2000000);
    assert(out.boost27_active == 0);

    /* 80% health hold = PM8550B hardware bypass: FCC=0, USB input stays active,
     * 67W PD-9V ICL still ramps cleanly to 3000 mA. */
    mk_state(&st, 1);
    mk_input(&in, 67U);
    in.soc_x100 = 8000;
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.charge_limit_bypass_once = 0;
    (void)drive_to_active_9v(&st, &in, &out, 67U);
    in.vbus_uv = 8100000;
    for (i = 0; i < 6; i++) run_step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(out.set_fcc_ua <= 0);
    assert(out.set_charger_en != 0);
    assert(out.suspend_charger == 0);
    assert(st.pd_req_mv == 9000);
}

int main(void) {
    test_smart_charge_reassert_logic();
    test_45w_stable_ramp_3000();
    test_67w_fast_ramp_and_stale_1a5();
    test_1500_ceiling_recovery_and_aicl_relatch();
    test_thermal_and_bypass_limits_preserved();
    printf("PASS: test_qcompower_s0ix_ramp_host (S0ix/replug SmartCharge re-assert + 45W/67W PD ramp + AICL recovery)\n");
    return 0;
}
