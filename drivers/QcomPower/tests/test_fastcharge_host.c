/*
 * test_fastcharge_host.c - Host ASan+UBSan safety interlock test suite for
 * QcomPower v2.6.0.0 safe 9V/3A (27W) USB-PD step-up policy + 80% battery
 * health protection (PM8550B hardware system bypass power) + Win11 Smart
 * Charging heart flag computation.
 *
 * Exercises the exact production policy in src/qcompower_fc_policy.h:
 *   1) 9V hard voltage cap (never requests > 9000 mV)
 *   2) 10.2V VBUS OVP latch
 *   3) 1S Vbat=4299/4300/4450/4500 mV taper & fault latch
 *   4) 2S Vbat >= 5000 mV abort guard
 *   5) Thermal hysteresis (0/5..10/10..38/38..43/43..45/>=53C + 40C resume)
 *   6) Sc8547Ready == 0 blocks 9V while still lifting 5V DCP to 2A-3A
 *   7) Active-9V two-tier VBUS UV: mild cable droop (250 mA AICL step, stays 9V)
 *      vs true brownout (< 7400 mV or collapse at 1500 mA floor -> 5V + latch)
 *   8) EnableFastCharge == 0 legacy revert and == 2 18W cap
 *   9) PowerMaxW=18 stays 2A vs PowerMaxW=45 ramps 500..3000 mA
 *  10) QC 9V never exceeds 2A; DCP QC detect gated on Sc8547Ready/allowHv
 *  11) v2.5.1.0 PowerMaxW=25 / 22W boost gate + charger cap + 8-poll WAIT_9V
 *  12) v2.5.1.0 live regression: bypass_active stuck -> FCC 0/0; recovery + mode toggle
 *  13) v2.5.1.0 FCC active in 9V (4000 mA) / 5V high (3000 mA) + Vbat taper
 *  14) v2.5.2.0 80% enter hardware bypass: ICL/USB input stays active, FCC=0
 *  15) v2.5.2.0 79%/78% hysteresis hold, 77% re-arm resume FCC (9V still active)
 *  16) v2.5.2.0 ChargeLimitBypassOnce=1 immediate resume to 100%; Enable=0 clear
 *  17) v2.5.2.0 unplug auto-reset ChargeLimitBypassOnce 1->0 + active latch clear
 *  18) v2.5.2.0 thermal suspend priority over bypass + recovery back into bypass
 *  19) v2.5.2.0 ChargeLimitPercent clamp 60..95 and per-limit enter/rearm edges
 *  20) v2.6.0.0 Win11 Smart Charging heart flag (enable && !bypass_once)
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

static void mk_input(QFCP_INPUT *in) {
    memset(in, 0, sizeof(*in));
    in->enable_mode = 1;
    in->attach_polls = 3;
    in->temp_x100 = 2500;          /* 25.0 C */
    in->temp_valid = 1;
    in->volt_uv = 4000000;         /* 4.000 V */
    in->volt_valid = 1;
    in->curr_ua = -1500000;        /* charging (OPD2404 discharge-positive convention) */
    in->curr_valid = 1;
    in->batt_status = 2;           /* charging */
    in->batt_status_valid = 1;
    in->soc_x100 = 5000;           /* 50.00% */
    in->soc_valid = 1;
    in->vbus_uv = 5000000;
    in->vbus_valid = 1;
    in->usb_curr_max_ua = 5000000; /* 5 A PDO */
    in->usb_curr_max_valid = 1;
    in->usb_limit_ua = 500000;     /* initial 5V 500 mA */
    in->usb_limit_valid = 1;
    in->usb_adap_type = 6;         /* PD */
    in->usb_adap_valid = 1;
    in->usb_subtype = 0;
    in->usb_subtype_valid = 1;
    in->vbus_collapse = 0;
    in->vbus_collapse_valid = 1;
    in->power_max_w = 45U;
    in->charger_enabled = 1;
    in->charger_enabled_valid = 1;
}

static int apply_ok_cb(void *ctx) {
    int *calls = (int *)ctx;
    if (calls) (*calls)++;
    return 1;
}

static int apply_fail_cb(void *ctx) {
    (void)ctx;
    return 0;
}

static void check_voltage_cap(const QFCP_OUT *out) {
    if (out->set_pd_mv != -1) {
        assert(out->set_pd_mv == 0 || out->set_pd_mv == 5000 || out->set_pd_mv == 9000);
    }
    if (out->set_qc_mv != -1) {
        assert(out->set_qc_mv == 0 || out->set_qc_mv == 5000 || out->set_qc_mv == 9000);
    }
    if (out->set_icl_ua != -1) {
        assert(out->set_icl_ua >= 500000 && out->set_icl_ua <= 3000000);
    }
    if (out->set_fcc_ua != -1) {
        assert(out->set_fcc_ua >= 0 && out->set_fcc_ua <= 4000000);
    }
    if (out->set_fv_mv != -1) {
        assert(out->set_fv_mv >= 3300 && out->set_fv_mv <= 4455);
    }
}

static void step(QFCP_STATE *st, const QFCP_INPUT *in, QFCP_OUT *out) {
    qfcp_step(st, in, out, NULL, NULL);
    check_voltage_cap(out);
}

/* Drive IDLE -> DROP_ICL -> WAIT_9V -> ACTIVE_9V. Step 3 also emits the first
 * +500 mA ramp step (500 -> 1000 mA). On return *in has VBUS 9V readback and
 * st->mode == FC_MODE_PD_9V. */
static void drive_to_active_9v(QFCP_STATE *st, QFCP_INPUT *in, QFCP_OUT *out) {
    int calls = 0;
    qfcp_step(st, in, out, apply_ok_cb, &calls);
    check_voltage_cap(out);
    assert(calls == 1);
    assert(st->hv_stage == FC_HV_DROP_ICL);
    assert(out->set_icl_ua == 500000);
    assert(out->set_fv_mv == 4455);
    assert(out->set_pd_mv == -1);
    in->usb_limit_ua = out->set_icl_ua;

    step(st, in, out);
    assert(st->hv_stage == FC_HV_WAIT_9V);
    assert(out->set_pd_mv == 9000);
    assert(st->pd_req_mv == 9000);

    in->vbus_uv = 9000000;
    step(st, in, out);
    assert(st->hv_stage == FC_HV_ACTIVE_9V);
    assert(st->mode == FC_MODE_PD_9V);
    assert(out->set_icl_ua == 1000000);
    in->usb_limit_ua = out->set_icl_ua;
}

static void ramp_to_3000(QFCP_STATE *st, QFCP_INPUT *in, QFCP_OUT *out) {
    int i;
    for (i = 0; i < 8; i++) {
        step(st, in, out);
        if (out->set_icl_ua >= 0) in->usb_limit_ua = out->set_icl_ua;
    }
    assert(st->applied_icl_ua == 3000000);
}

static void fresh_active_3000(QFCP_STATE *st, QFCP_INPUT *in, QFCP_OUT *out) {
    mk_state(st, 1);
    mk_input(in);
    drive_to_active_9v(st, in, out);
    ramp_to_3000(st, in, out);
    assert(st->mode == FC_MODE_PD_9V);
    assert(st->target_icl_ua == 3000000);
}

/* ------------------------------------------------------------------------- */
/* 1. 9V hard voltage cap + randomized continuous invariant sweep            */
/* ------------------------------------------------------------------------- */
static void test_9v_hard_cap_and_fuzz(void) {
    static const int32_t temps[] = { -500, 0, 400, 900, 1000, 2500, 3599, 3600,
                                     3700, 3799, 3800, 4299, 4300, 4499, 4500,
                                     5300, 9000 };
    static const int32_t volts_uv[] = { 4000000, 4299000, 4300000, 4375000,
                                        4449000, 4450000, 4500000, 5000000 };
    static const int32_t vbuses_uv[] = { 5000000, 7399000, 7400000, 7600000,
                                         7800000, 8200000, 9000000, 10200000,
                                         10201000 };
    static const int32_t adaps[] = { 2, 3, 5, 6, 17, 0 };
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    uint32_t seed = 0x51A7E123U;
    int i;

    mk_state(&st, 1);
    mk_input(&in);
    for (i = 0; i < 30000; i++) {
        seed = seed * 1664525U + 1013904223U;
        uint32_t r = seed;
        if ((i % 500) == 0) mk_state(&st, (i % 1000) == 0 ? 0 : 1);
        mk_input(&in);
        in.enable_mode = (int32_t)(r % 3U);
        r /= 3U;
        in.temp_x100 = temps[r % (sizeof(temps) / sizeof(temps[0]))];
        r /= 32U;
        in.temp_valid = (int32_t)(r & 1U);
        r >>= 1;
        in.volt_uv = volts_uv[r % (sizeof(volts_uv) / sizeof(volts_uv[0]))];
        r /= 16U;
        in.volt_valid = 1;
        r >>= 1;
        in.vbus_uv = vbuses_uv[r % (sizeof(vbuses_uv) / sizeof(vbuses_uv[0]))];
        r /= 16U;
        in.usb_adap_type = adaps[r % (sizeof(adaps) / sizeof(adaps[0]))];
        r /= 8U;
        in.usb_subtype = (r & 1U) ? 4 : 0;
        r >>= 1;
        in.vbus_collapse = (int32_t)(r & 1U);
        r >>= 1;
        in.usb_curr_max_ua = (r & 1U) ? 5000000 : 2000000;
        r >>= 1;
        in.power_max_w = (r & 1U) ? 45U : 18U;
        r >>= 1;
        in.soc_x100 = (int32_t)((r % 101U) * 100U);
        /* v2.5.2.0: randomize ChargeLimit parameters (incl. out-of-range pct). */
        r /= 101U;
        {
            static const int32_t cl_pcts[] = { 0, 50, 60, 77, 80, 95, 100 };
            in.charge_limit_enable = (int32_t)(r & 1U);
            r >>= 1;
            in.charge_limit_bypass_once = (int32_t)(r & 1U);
            r >>= 1;
            in.charge_limit_percent = cl_pcts[r % (sizeof(cl_pcts) / sizeof(cl_pcts[0]))];
        }

        qfcp_step(&st, &in, &out, (i % 7 == 0) ? apply_ok_cb : NULL, NULL);
        check_voltage_cap(&out);

        /* v2.5.2.0 charge-limit invariants. */
        if (in.charge_limit_enable == 0 || in.charge_limit_bypass_once != 0) {
            assert(st.charge_limit_active == 0);
        }
        if (st.charge_limit_active && !st.thermal_suspended && !st.s2_guard) {
            /* Hardware system bypass = FCC 0 while USB input stays enabled. */
            assert(st.applied_fcc_ua == 0);
            assert(st.target_fcc_ua >= 0);
            assert(out.set_charger_en != 0);
            assert(out.suspend_charger == 0);
            if (out.set_fcc_ua != -1) assert(out.set_fcc_ua <= 0);
        }
        /* Legacy mode 0 bypasses the thermal guard (v2.5.1.0 legacy behavior). */
        if (st.thermal_suspended && in.enable_mode != 0) {
            assert(out.set_charger_en <= 0);
            assert(st.target_fcc_ua == 0);
            assert(st.applied_fcc_ua == 0);
        }

        /* Never request > 9000 mV or store a request outside {0,5000,9000}. */
        assert(st.pd_req_mv == 0 || st.pd_req_mv == 5000 || st.pd_req_mv == 9000);
        assert(st.qc_req_mv == 0 || st.qc_req_mv == 5000 || st.qc_req_mv == 9000);

        /* Hard latches must force 5V requests only. */
        if (st.vbat_fault || st.s2_guard || st.hv_latched_off) {
            assert(st.pd_req_mv <= 5000);
            assert(st.qc_req_mv <= 5000);
        }
        /* Legacy 0 = never a 9V request or >5V request. */
        if (in.enable_mode == 0) {
            assert(out.set_pd_mv <= 5000);
            assert(out.set_qc_mv <= 5000);
            assert(st.pd_req_mv <= 5000);
            assert(st.qc_req_mv <= 5000);
        }
        /* Mode 2 = 18W cap: never step ICL above 2000 mA. */
        if (in.enable_mode == 2 && out.set_icl_ua >= 0) {
            assert(out.set_icl_ua <= 2000000);
        }
        /* >2A is only ever emitted in mode 1 with SC8547 verified and PD only. */
        if (out.set_icl_ua > 2000000) {
            assert(in.enable_mode == 1);
            assert(st.sc8547_ready == 1);
            assert(st.qc_req_mv <= 5000);
        }
        /* Outside 10..43C band, no new 9V request may be emitted. */
        if (in.temp_valid && (in.temp_x100 < 1000 || in.temp_x100 >= 4300)) {
            assert(out.set_pd_mv != 9000);
            assert(out.set_qc_mv != 9000);
        }
        /* OV > 10.2V latches HV off immediately when policy runs (not suspended/legacy). */
        if (in.enable_mode != 0 && !st.thermal_suspended && in.temp_valid &&
            in.temp_x100 >= 0 && in.temp_x100 < 5300 &&
            in.vbus_valid && in.vbus_uv > 10200000) {
            assert(st.hv_latched_off == 1);
            assert(st.pd_req_mv <= 5000);
        }
        if (out.set_icl_ua >= 0) {
            assert(out.set_icl_ua >= 500000 && out.set_icl_ua <= 3000000);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* 2. 10.2V VBUS OVP latch                                                    */
/* ------------------------------------------------------------------------- */
static void test_vbus_ovp_latch(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    fresh_active_3000(&st, &in, &out);

    /* Exactly 10200 mV is within the allowed 9V window (<= 10200 mV). */
    in.vbus_uv = 10200000;
    step(&st, &in, &out);
    assert(st.hv_latched_off == 0);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.pd_req_mv == 9000);
    assert(st.target_icl_ua == 3000000);

    /* 10201 mV > vbus_ov_thr_mv (10200 mV): hard OVP latch, drop 9V immediately. */
    in.vbus_uv = 10201000;
    step(&st, &in, &out);
    assert(out.hv_down == 1);
    assert(out.set_pd_mv == 5000);
    assert(st.pd_req_mv == 5000);
    assert(st.hv_latched_off == 1);
    assert(st.hv_stage == FC_HV_FALLBACK_5V);
    assert(st.mode != FC_MODE_PD_9V);

    /* Even after VBUS returns to 9V, HV stays latched off for this plug session. */
    in.vbus_uv = 9000000;
    for (i = 0; i < 6; i++) {
        step(&st, &in, &out);
        assert(out.set_pd_mv != 9000);
        assert(st.pd_req_mv == 5000);
        assert(st.hv_latched_off == 1);
        assert(st.mode != FC_MODE_PD_9V);
    }
}

/* ------------------------------------------------------------------------- */
/* 3. 1S Vbat = 4299 / 4300 / 4450 / 4500 mV taper & fault latch             */
/* ------------------------------------------------------------------------- */
static void test_vbat_taper_and_fault(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;

    /* 4299 mV (< 4300): full 27W / 3000 mA allowed. */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4299000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 3000000);
    assert(st.pd_req_mv == 9000);

    /* 4300 mV: taper engaged -> strictly below 3000 mA, above 2000 mA. */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4300000;
    step(&st, &in, &out);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 2900000);
    assert(st.target_icl_ua < 3000000 && st.target_icl_ua > 2000000);
    assert(out.set_icl_ua == 2900000);

    /* 4375 mV midpoint: 2450 mA (linear taper). */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4375000;
    step(&st, &in, &out);
    assert(st.target_icl_ua == 2450000);
    assert(out.set_icl_ua == 2450000);

    /* 4449 mV: near the 2000 mA floor. */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4449000;
    step(&st, &in, &out);
    assert(st.target_icl_ua == 2006000);
    assert(out.set_icl_ua == 2006000);

    /* 4450 mV: allowHv false -> drop 9V request back to 5V. */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4450000;
    step(&st, &in, &out);
    assert(out.set_pd_mv == 5000);
    assert(st.pd_req_mv == 5000);
    assert(st.hv_stage != FC_HV_ACTIVE_9V);
    assert(st.mode != FC_MODE_PD_9V);

    /* 4500 mV: 1S fault latch, HV permanently latched off this session. */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4500000;
    step(&st, &in, &out);
    assert(out.vbat_fault_new == 1);
    assert(out.set_pd_mv == 5000);
    assert(st.vbat_fault == 1);
    assert(st.hv_latched_off == 1);
    assert(st.pd_req_mv == 5000);
    assert(st.mode != FC_MODE_PD_9V);

    /* 5000 mV: 2S guard abort too. */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 5000000;
    step(&st, &in, &out);
    assert(out.s2_guard_new == 1);
    assert(st.s2_guard == 1);
    assert(st.hv_latched_off == 1);
    assert(out.set_pd_mv == 5000);
    assert(st.pd_req_mv == 5000);
}

/* ------------------------------------------------------------------------- */
/* 4. 2S Vbat >= 5000 mV abort guard                                          */
/* ------------------------------------------------------------------------- */
static void test_2s_guard_abort(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4999000;
    step(&st, &in, &out);
    assert(st.s2_guard == 0);
    assert(st.vbat_fault == 1); /* >= 4500 mV trips 1S fault first */

    mk_state(&st, 1);
    mk_input(&in);
    in.volt_uv = 5000000;
    in.vbus_uv = 5000000;
    step(&st, &in, &out);
    assert(out.s2_guard_new == 1);
    assert(st.s2_guard == 1);
    assert(st.hv_latched_off == 1);
    assert(out.set_pd_mv == -1 || out.set_pd_mv == 5000);
    assert(st.mode == FC_MODE_IDLE_5V);
    assert(st.target_icl_ua == 0);
    assert(st.target_fcc_ua == 0);

    /* Even a fresh 9V-looking VBUS cannot revive requests under 2S guard. */
    in.vbus_uv = 9000000;
    in.volt_uv = 7000000;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        assert(out.set_pd_mv != 9000);
        assert(st.pd_req_mv <= 5000);
        assert(st.s2_guard == 1);
        assert(st.mode == FC_MODE_IDLE_5V);
        assert(st.target_icl_ua == 0);
        assert(st.target_fcc_ua == 0);
    }
}

/* ------------------------------------------------------------------------- */
/* 5. Thermal hysteresis                                                      */
/* ------------------------------------------------------------------------- */
static void test_thermal_hysteresis(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;

    /* <0 C: thermal suspend (CHARGER_EN=0, ICL 500mA, FCC 0). */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = -50;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 1);
    assert(out.thermal_changed == 1);
    assert(out.suspend_charger == 1);
    assert(out.set_charger_en == 0);
    assert(out.set_pd_mv == 5000);
    assert(out.set_icl_ua == 500000);
    assert(out.set_fcc_ua == 0);
    assert(st.mode == FC_MODE_IDLE_5V);
    assert(st.target_icl_ua == 500000);
    assert(st.target_fcc_ua == 0);

    /* Resume at 25 C (2..40 C window), re-enable charger when readback shows 0. */
    in.temp_x100 = 2500;
    in.charger_enabled = 0;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 0);
    assert(out.thermal_changed == 1);
    assert(out.set_charger_en == 1);
    assert(st.we_suspended_chg == 0);

    /* 5..10 C: 5V 2A shoulder, never 9V. */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 700;
    step(&st, &in, &out);
    assert(out.set_pd_mv == 5000);
    assert(st.mode != FC_MODE_PD_9V);
    assert(st.target_icl_ua == 2000000);
    assert(out.set_icl_ua <= 2000000);

    /* 10..38 C: 9V/3A 27W. Check lower edge 10.0 C and top edge just below 38.0 C. */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 1000;
    step(&st, &in, &out);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 3000000);

    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 3799;
    step(&st, &in, &out);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.boost27_hold == 0);
    assert(st.target_icl_ua == 3000000);

    /* 38.0 C: exit 27W -> 9V/2A 18W, do NOT drop 9V. Hysteresis until <=36.0 C. */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 3800;
    step(&st, &in, &out);
    assert(st.boost27_hold == 1);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(out.set_pd_mv != 5000);
    assert(st.target_icl_ua == 2000000);
    assert(out.set_icl_ua == 2000000);

    in.temp_x100 = 3700; /* still above 36.0 C re-arm */
    step(&st, &in, &out);
    assert(st.boost27_hold == 1);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 2000000);

    in.temp_x100 = 3600; /* <=36.0 C re-arm -> 27W allowed again */
    step(&st, &in, &out);
    assert(st.boost27_hold == 0);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 3000000);
    assert(out.set_icl_ua == 2500000); /* smooth +500 mA ramp */

    /* 43.0..45.0 C: 5V 2A only (9V hold exits at >=43.0 C). */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 4300;
    step(&st, &in, &out);
    assert(st.hv_thermal_hold == 1);
    assert(out.set_pd_mv == 5000);
    assert(st.mode != FC_MODE_PD_9V);
    assert(st.target_icl_ua == 2000000);
    assert(st.hv_stage != FC_HV_ACTIVE_9V);

    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 4499;
    step(&st, &in, &out);
    assert(st.mode != FC_MODE_PD_9V);
    assert(st.target_icl_ua == 2000000);

    /* 45..53 C: 5V 1.2A / 1.0A derate. */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 4600;
    step(&st, &in, &out);
    assert(st.mode != FC_MODE_PD_9V);
    assert(st.target_icl_ua == 1200000);
    assert(st.target_fcc_ua == 1000000);

    /* >=53 C suspend; 41 C still suspended; 40 C resumes. */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 5300;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 1);
    assert(out.set_charger_en == 0);
    assert(out.suspend_charger == 1);

    in.temp_x100 = 4100;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 1); /* >40.0 C stays suspended */

    in.temp_x100 = 4000;
    in.charger_enabled = 0;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 0);
    assert(out.thermal_changed == 1);
    assert(out.set_charger_en == 1); /* resume threshold exactly 40.0 C */

    /* Cold band 0..5 C: 1A derate, still 5V. */
    fresh_active_3000(&st, &in, &out);
    in.temp_x100 = 200;
    step(&st, &in, &out);
    assert(out.set_pd_mv == 5000);
    assert(st.mode != FC_MODE_PD_9V);
    assert(st.target_icl_ua == 1000000);
    assert(st.target_fcc_ua == 1000000);
}

/* ------------------------------------------------------------------------- */
/* 6. Sc8547Ready == 0 blocks 9V while 5V DCP lifts to 2A-3A                  */
/* ------------------------------------------------------------------------- */
static void test_sc8547_not_ready_blocks_9v(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    /* PD attached but SC8547A not ready: no 9V ever, 5V PD ramps to 3000 mA. */
    mk_state(&st, 0);
    mk_input(&in);
    for (i = 0; i < 10; i++) {
        step(&st, &in, &out);
        assert(out.set_pd_mv != 9000);
        assert(st.pd_req_mv <= 5000);
        assert(st.hv_stage == FC_HV_IDLE);
        assert(st.mode != FC_MODE_PD_9V);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.mode == FC_MODE_5V_HIGH);

    /* DCP adapter with SC8547Ready==0: still lifts 5V to 3000 mA, no QC detect. */
    mk_state(&st, 0);
    mk_input(&in);
    in.usb_adap_type = 2; /* DCP */
    in.usb_subtype = 0;
    in.usb_curr_max_ua = 3000000;
    in.vbus_uv = 5000000;
    for (i = 0; i < 10; i++) {
        step(&st, &in, &out);
        assert(out.set_qc_mv != 9000);
        assert(out.set_qc_mv != 0); /* DCP QC detect must NOT fire without SC8547 */
        assert(st.qc_req_mv == 0);
        assert(st.hv_stage == FC_HV_IDLE);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.mode == FC_MODE_5V_HIGH);
    assert(st.qc_detect_sent == 0);

    /* SC8547 dual-side re-verify failure before 9V: FALLBACK_5V, ready=0, no 9V. */
    mk_state(&st, 1);
    mk_input(&in);
    qfcp_step(&st, &in, &out, apply_fail_cb, NULL);
    check_voltage_cap(&out);
    assert(out.sc8547_fail == 1);
    assert(st.sc8547_ready == 0);
    assert(st.hv_stage == FC_HV_FALLBACK_5V);
    assert(out.set_pd_mv != 9000);
    for (i = 0; i < 6; i++) {
        step(&st, &in, &out);
        assert(out.set_pd_mv != 9000);
        assert(st.pd_req_mv <= 5000);
    }

    /* Enqueue-time defense-in-depth clamp. */
    assert(qfcp_clamp_icl_enqueue_ua(3500000, 9000, 0, 1, 1, 0) == 3000000);
    assert(qfcp_clamp_icl_enqueue_ua(3000000, 9000, 0, 1, 2, 0) == 2000000);
    assert(qfcp_clamp_icl_enqueue_ua(3000000, 9000, 0, 0, 1, 0) == 2000000);
    assert(qfcp_clamp_icl_enqueue_ua(3000000, 0, 9000, 1, 1, 0) == 2000000);
    assert(qfcp_clamp_icl_enqueue_ua(3000000, 9000, 0, 1, 1, 2500000) == 2500000);
    assert(qfcp_clamp_icl_enqueue_ua(100000, 9000, 0, 1, 1, 0) == 500000);
    assert(qfcp_clamp_icl_enqueue_ua(3000000, 5000, 0, 0, 1, 0) == 3000000);
}

/* ------------------------------------------------------------------------- */
/* 7. Active-9V two-tier VBUS UV (v2.5.1.0):                                  */
/*    Tier 1 mild cable droop 7500..7999 mV: 250 mA AICL step-down (floor     */
/*    1500 mA), latch ceiling, STAY at 9V, NO hv_latched_off.                 */
/*    Tier 2 true brownout < 7400 mV (or collapse at <=1500 mA floor):        */
/*    step down, drop to 5V, latch hv_latched_off.                            */
/* ------------------------------------------------------------------------- */
static void test_vbus_collapse_ceiling(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    /* --- Tier 1: VBUS_COLLAPSE at 9V 3000 mA (> 1500 mA floor): mild droop.
     * 250 mA step to 2750 mA, ceiling 2750 mA, stays PD_9V, hv_latched_off 0. */
    fresh_active_3000(&st, &in, &out);
    in.vbus_collapse = 1;
    step(&st, &in, &out);
    assert(out.collapse_flag == 1);
    assert(out.hv_down == 0);
    assert(out.set_pd_mv == -1);
    assert(out.set_icl_ua == 2750000);
    assert(st.collapse_ceiling_ua == 2750000);
    assert(st.applied_icl_ua == 2750000);
    assert(st.target_icl_ua == 2750000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.pd_req_mv == 9000);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.hv_latched_off == 0);
    assert(st.mode == FC_MODE_PD_9V);
    assert(out.boost27_active == 1);
    in.usb_limit_ua = out.set_icl_ua;

    /* Droop flag clears & VBUS recovers: pinned at the latched 2750 mA ceiling
     * but still 9V PD (no 5V fallback, no relatch). */
    in.vbus_collapse = 0;
    in.vbus_uv = 9000000;
    for (i = 0; i < 6; i++) {
        step(&st, &in, &out);
        assert(out.set_pd_mv == -1);
        assert(out.hv_down == 0);
        assert(st.pd_req_mv == 9000);
        assert(st.collapse_ceiling_ua == 2750000);
        assert(st.target_icl_ua == 2750000);
        assert(st.applied_icl_ua == 2750000);
        assert(st.target_fcc_ua == 4000000);
        assert(st.hv_latched_off == 0);
        assert(st.mode == FC_MODE_PD_9V);
    }

    /* --- Tier 1: 7950 mV (live 8424 mV @ 1.87 A -> ~7900-8000 mV @ 2.6 A)
     * steps 250 mA down and STAYS at 9V. --- */
    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 7950000;
    step(&st, &in, &out);
    assert(out.collapse_flag == 1);
    assert(out.hv_down == 0);
    assert(out.set_pd_mv == -1);
    assert(out.set_icl_ua == 2750000);
    assert(st.collapse_ceiling_ua == 2750000);
    assert(st.pd_req_mv == 9000);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.hv_latched_off == 0);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 2750000);
    assert(st.target_fcc_ua == 4000000);

    /* 8100 mV is above the 8.0 V droop edge: full 3000 mA 27W stays clean. */
    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 8100000;
    step(&st, &in, &out);
    assert(out.collapse_flag == 0);
    assert(st.collapse_ceiling_ua == 0);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(out.boost27_active == 1);

    /* 7999 mV is still droop; 8000 mV exactly is clean 27W boost. */
    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 7999000;
    step(&st, &in, &out);
    assert(out.collapse_flag == 1);
    assert(out.set_icl_ua == 2750000);
    assert(st.hv_latched_off == 0);
    assert(st.mode == FC_MODE_PD_9V);

    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 8000000;
    step(&st, &in, &out);
    assert(out.collapse_flag == 0);
    assert(st.collapse_ceiling_ua == 0);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 3000000);

    /* 7500 mV and 7400 mV are still Tier-1 droop (stay at 9V, no HV latch). */
    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 7500000;
    step(&st, &in, &out);
    assert(out.collapse_flag == 1);
    assert(out.hv_down == 0);
    assert(out.set_icl_ua == 2750000);
    assert(st.hv_latched_off == 0);
    assert(st.mode == FC_MODE_PD_9V);

    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 7400000;
    step(&st, &in, &out);
    assert(out.hv_down == 0);
    assert(out.set_icl_ua == 2750000);
    assert(st.hv_latched_off == 0);
    assert(st.mode == FC_MODE_PD_9V);

    /* --- Tier 2: VBUS < 7400 mV while ACTIVE_9V is a true brownout:
     * drop cleanly to 5V, latch hv_latched_off, latch the session ceiling. --- */
    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 7399000;
    step(&st, &in, &out);
    assert(out.collapse_flag == 1);
    assert(out.hv_down == 1);
    assert(out.set_pd_mv == 5000);
    assert(out.set_icl_ua == 2500000);
    assert(st.collapse_ceiling_ua == 2500000);
    assert(st.pd_req_mv == 5000);
    assert(st.hv_stage == FC_HV_FALLBACK_5V);
    assert(st.hv_latched_off == 1);
    assert(st.mode != FC_MODE_PD_9V);

    /* Session ceiling + HV latch hold after VBUS recovers; FCC stays active. */
    in.vbus_uv = 5000000;
    for (i = 0; i < 6; i++) {
        step(&st, &in, &out);
        assert(out.set_pd_mv != 9000);
        assert(st.collapse_ceiling_ua == 2500000);
        assert(st.target_icl_ua <= 2500000);
        assert(st.applied_icl_ua <= 2500000);
        assert(st.hv_latched_off == 1);
        assert(st.target_fcc_ua > 0);
        assert(st.applied_fcc_ua > 0);
    }

    /* --- Tier 1 repeated droop walks 3000 -> 1500 mA floor (250 mA steps)
     * while staying at 9V PD with FCC 4000 mA active. --- */
    fresh_active_3000(&st, &in, &out);
    in.vbus_uv = 7800000;
    for (i = 0; i < 6; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
        assert(out.hv_down == 0);
        assert(st.hv_latched_off == 0);
        assert(st.pd_req_mv == 9000);
    }
    assert(st.applied_icl_ua == 1500000);
    assert(st.collapse_ceiling_ua == 1500000);
    assert(st.target_icl_ua == 1500000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);

    /* Still in the droop band at the 1500 mA floor without a collapse flag:
     * pinned at 1500 mA, still 9V, no further ICL writes. */
    step(&st, &in, &out);
    assert(out.set_icl_ua == -1);
    assert(out.hv_down == 0);
    assert(st.applied_icl_ua == 1500000);
    assert(st.hv_latched_off == 0);
    assert(st.mode == FC_MODE_PD_9V);

    /* VBUS_COLLAPSE flag at the <= 1500 mA droop floor is a true brownout:
     * step down 500 mA to 1000 mA, drop to 5V and latch hv_latched_off. */
    in.vbus_uv = 9000000;
    in.vbus_collapse = 1;
    step(&st, &in, &out);
    assert(out.collapse_flag == 1);
    assert(out.hv_down == 1);
    assert(out.set_pd_mv == 5000);
    assert(out.set_icl_ua == 1000000);
    assert(st.collapse_ceiling_ua == 1000000);
    assert(st.hv_latched_off == 1);
    assert(st.hv_stage == FC_HV_FALLBACK_5V);
    assert(st.mode != FC_MODE_PD_9V);
    assert(st.pd_req_mv == 5000);

    /* 5V collapse (DCP 3000 mA): step down 500 mA + latch ceiling, no HV drop. */
    mk_state(&st, 1);
    mk_input(&in);
    in.usb_adap_type = 2;
    in.usb_subtype = 0;
    in.usb_curr_max_ua = 3000000;
    in.vbus_uv = 5000000;
    for (i = 0; i < 10; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.applied_icl_ua == 3000000);
    assert(st.mode == FC_MODE_5V_HIGH);
    in.vbus_collapse = 1;
    step(&st, &in, &out);
    assert(out.collapse_flag == 1);
    assert(out.set_icl_ua == 2500000);
    assert(st.collapse_ceiling_ua == 2500000);
    assert(st.hv_latched_off == 0);
    assert(st.mode == FC_MODE_5V_HIGH);
    in.vbus_collapse = 0;
    for (i = 0; i < 5; i++) {
        step(&st, &in, &out);
        assert(out.set_icl_ua <= 2500000);
        assert(st.target_icl_ua <= 2500000);
    }
}

/* ------------------------------------------------------------------------- */
/* 8. EnableFastCharge == 0 legacy revert and == 2 18W cap                    */
/* ------------------------------------------------------------------------- */
static void test_enable_fastcharge_modes(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i, max_icl = 0;

    /* Mode 0: legacy 5V safe. Starting from active 9V 3A, drop to 5V immediately. */
    fresh_active_3000(&st, &in, &out);
    in.enable_mode = 0;
    step(&st, &in, &out);
    assert(out.set_pd_mv == 5000);
    assert(st.pd_req_mv == 5000);
    assert(st.hv_stage == FC_HV_IDLE);
    assert(st.mode == FC_MODE_IDLE_5V);
    assert(st.target_icl_ua == 0);
    assert(st.target_fcc_ua == 0);
    assert(out.mode == FC_MODE_IDLE_5V);

    /* Legacy mode resumes a thermally suspended charger. */
    st.we_suspended_chg = 1;
    in.charger_enabled = 0;
    step(&st, &in, &out);
    assert(out.set_charger_en == 1);
    assert(st.we_suspended_chg == 0);

    /* Mode 2: conservative 9V capped at 18W / 2000 mA even with 45W charger. */
    mk_state(&st, 1);
    mk_input(&in);
    in.enable_mode = 2;
    in.power_max_w = 45U;
    in.usb_curr_max_ua = 5000000;
    drive_to_active_9v(&st, &in, &out);
    assert(st.mode == FC_MODE_PD_9V);
    for (i = 0; i < 10; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) {
            if (out.set_icl_ua > max_icl) max_icl = out.set_icl_ua;
            in.usb_limit_ua = out.set_icl_ua;
        }
    }
    assert(max_icl == 2000000);
    assert(st.target_icl_ua == 2000000);
    assert(st.applied_icl_ua == 2000000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.pd_req_mv == 9000);
}

/* ------------------------------------------------------------------------- */
/* 9. PowerMaxW=18 stays 2A vs PowerMaxW=45 ramps 500 -> 1000 ... -> 3000 mA  */
/* ------------------------------------------------------------------------- */
static void test_powermax_ramp(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int vals[10];
    int n, i;

    /* PowerMaxW = 18 (and UsbCurrMax = 2 A): 9V active but capped at 2A / 18W. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 18U;
    in.usb_curr_max_ua = 2000000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_DROP_ICL);
    assert(st.applied_icl_ua == 500000);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_WAIT_9V);
    in.vbus_uv = 9000000;
    n = 0;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) {
            assert(n < 10);
            vals[n++] = out.set_icl_ua;
            in.usb_limit_ua = out.set_icl_ua;
        }
    }
    assert(n == 3);
    assert(vals[0] == 1000000);
    assert(vals[1] == 1500000);
    assert(vals[2] == 2000000);
    assert(st.applied_icl_ua == 2000000);
    assert(st.target_icl_ua == 2000000);
    assert(st.mode == FC_MODE_PD_9V);

    /* PowerMaxW = 45: clean 500 -> 1000 -> 1500 -> 2000 -> 2500 -> 3000 mA ramp. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 45U;
    in.usb_curr_max_ua = 5000000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_DROP_ICL);
    assert(st.applied_icl_ua == 500000); /* initial 500 mA after ICL drop */
    vals[0] = st.applied_icl_ua;
    n = 1;
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_WAIT_9V);
    in.vbus_uv = 9000000;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) {
            assert(n < 10);
            vals[n++] = out.set_icl_ua;
            in.usb_limit_ua = out.set_icl_ua;
        }
    }
    assert(n == 6);
    assert(vals[0] == 500000);
    assert(vals[1] == 1000000);
    assert(vals[2] == 1500000);
    assert(vals[3] == 2000000);
    assert(vals[4] == 2500000);
    assert(vals[5] == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(out.boost27_active == 1);

    /* PowerMaxW calibration matches live v2.4.0.0 reading (9V * 5A = 45W). */
    assert(qfcp_calc_power_max_w(8409000, 1, 9000000, 1, 1875000, 1,
                                 5000000, 1, 3000000, 1) == 45U);
    assert(qfcp_calc_power_max_w(9000000, 1, 9000000, 1, 2000000, 1,
                                 2000000, 1, 2000000, 1) == 18U);
}

/* ------------------------------------------------------------------------- */
/* 10. QC 9V never exceeds 2A / DCP QC detect gated on allowHv                 */
/* ------------------------------------------------------------------------- */
static void test_qc_and_dcp(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    /* QC adapter (subtype 4) can reach 9V but NEVER >2000 mA (27W is PD-only). */
    mk_state(&st, 1);
    mk_input(&in);
    in.usb_adap_type = 0;
    in.usb_subtype = 4; /* QC */
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_DROP_ICL);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(out.set_qc_mv == 9000);
    assert(st.qc_req_mv == 9000);
    in.vbus_uv = 9000000;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        assert(out.set_icl_ua <= 2000000);
        assert(out.set_pd_mv != 9000);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.mode == FC_MODE_QC_9V);
    assert(st.target_icl_ua == 2000000);
    assert(st.applied_icl_ua == 2000000);

    /* DCP with SC8547 ready & attach_polls >= 2: QC detect once, no 9V. */
    mk_state(&st, 1);
    mk_input(&in);
    in.usb_adap_type = 2;
    in.usb_subtype = 0;
    in.usb_curr_max_ua = 3000000;
    in.attach_polls = 1;
    step(&st, &in, &out);
    assert(st.qc_detect_sent == 0);
    assert(out.set_qc_mv != 0);
    in.attach_polls = 2;
    step(&st, &in, &out);
    assert(out.set_qc_mv == 0);
    assert(st.qc_detect_sent == 1);
    step(&st, &in, &out);
    assert(out.set_qc_mv != 0); /* detect sent only once */
    assert(out.set_qc_mv != 9000);
    assert(st.mode == FC_MODE_5V_HIGH);
}

/* ------------------------------------------------------------------------- */
/* 11. v2.5.1.0: PowerMaxW=25 / 22W boost gate, charger cap, 8-poll WAIT_9V  */
/* ------------------------------------------------------------------------- */
static int ramp_after_wait(QFCP_STATE *st, QFCP_INPUT *in, QFCP_OUT *out,
                           int *vals, int maxv) {
    int i, n = 0;
    for (i = 0; i < 10; i++) {
        step(st, in, out);
        if (out->set_icl_ua >= 0) {
            assert(n < maxv);
            vals[n++] = out->set_icl_ua;
            in->usb_limit_ua = out->set_icl_ua;
        }
    }
    return n;
}

static void test_powermax25_boost_gate(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int vals[12];
    int n, i;

    /* WAIT_9V timeout is now 8 polls: a slow PD/PPS charger that keeps VBUS at 5V
     * for 7 polls must NOT fall back; 9V on the 8th poll still engages PD_9V. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 25U;
    in.usb_curr_max_ua = 5000000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_DROP_ICL);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_WAIT_9V);
    assert(out.set_pd_mv == 9000);
    for (i = 0; i < 7; i++) {
        step(&st, &in, &out);                    /* still 5V readback (5000 mV) */
        assert(st.hv_stage == FC_HV_WAIT_9V);
        assert(st.pd_req_mv == 9000);
        assert(st.mode != FC_MODE_PD_9V);
    }
    assert(st.hv_latched_off == 0);
    in.vbus_uv = 9000000;                        /* 8th poll: 9V arrives in time */
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.mode == FC_MODE_PD_9V);
    assert(out.hv_up == 1);
    in.usb_limit_ua = out.set_icl_ua;
    n = ramp_after_wait(&st, &in, &out, vals, 12);
    assert(n == 4);                              /* 1500, 2000, 2500, 3000 */
    assert(vals[3] == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.mode == FC_MODE_PD_9V);

    /* A charger that never reaches 9V still falls back on poll 8 and latches. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 25U;
    in.usb_curr_max_ua = 5000000;
    step(&st, &in, &out);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_WAIT_9V);
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        assert(st.hv_stage == FC_HV_WAIT_9V || st.hv_stage == FC_HV_FALLBACK_5V);
        assert(st.pd_req_mv == 5000 || st.pd_req_mv == 9000);
    }
    assert(st.hv_stage == FC_HV_FALLBACK_5V);
    assert(st.hv_latched_off == 1);
    assert(st.pd_req_mv == 5000);

    /* Live adapter shape: PowerMaxW=25 (e.g. 5V*5A or 9V*2.77A rounded) with a
     * 5 A PDO -> boost allowed, full 3000 mA ramp. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 25U;
    in.usb_curr_max_ua = 5000000;
    step(&st, &in, &out);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_WAIT_9V);
    in.vbus_uv = 9000000;
    n = ramp_after_wait(&st, &in, &out, vals, 12);
    assert(n == 5);
    assert(vals[0] == 1000000);
    assert(vals[1] == 1500000);
    assert(vals[2] == 2000000);
    assert(vals[3] == 2500000);
    assert(vals[4] == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_fcc_ua == 4000000);
    assert(out.boost27_active == 1);
    assert(st.mode == FC_MODE_PD_9V);

    /* PowerMaxW=25, UsbCurrMax=2.777 A -> charger cap = 2777 mA (not 3000). */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 25U;
    in.usb_curr_max_ua = 2777000;
    step(&st, &in, &out);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    in.vbus_uv = 9000000;
    n = ramp_after_wait(&st, &in, &out, vals, 12);
    assert(n == 5);
    assert(vals[3] == 2500000);
    assert(vals[4] == 2777000);
    assert(st.target_icl_ua == 2777000);
    assert(out.boost27_active == 1);
    assert(st.mode == FC_MODE_PD_9V);

    /* PowerMaxW=25 with UsbCurrMax invalid: charger cap = (25*1000)/9 = 2777 mA. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 25U;
    in.usb_curr_max_ua = 0;
    in.usb_curr_max_valid = 0;
    step(&st, &in, &out);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    in.vbus_uv = 9000000;
    n = ramp_after_wait(&st, &in, &out, vals, 12);
    assert(n == 5);
    assert(vals[4] == 2777000);
    assert(st.target_icl_ua == 2777000);
    assert(st.mode == FC_MODE_PD_9V);

    /* PowerMaxW=21 (< 22) and UsbCurrMax=2.0 A (< 2.5 A): boost NOT allowed,
     * safe 9V 18W 2000 mA cap, no boost27 event. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 21U;
    in.usb_curr_max_ua = 2000000;
    step(&st, &in, &out);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    in.vbus_uv = 9000000;
    n = ramp_after_wait(&st, &in, &out, vals, 12);
    assert(n == 3);
    assert(vals[0] == 1000000);
    assert(vals[1] == 1500000);
    assert(vals[2] == 2000000);
    assert(st.target_icl_ua == 2000000);
    assert(st.applied_icl_ua == 2000000);
    assert(out.boost27_active == 0);
    assert(st.mode == FC_MODE_PD_9V);

    /* PowerMaxW=22 exactly & UsbCurrMax=2.0 A: eligible, charger cap 2000 mA. */
    mk_state(&st, 1);
    mk_input(&in);
    in.power_max_w = 22U;
    in.usb_curr_max_ua = 2000000;
    step(&st, &in, &out);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    in.vbus_uv = 9000000;
    n = ramp_after_wait(&st, &in, &out, vals, 12);
    assert(n == 3);
    assert(st.target_icl_ua == 2000000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);

    /* PowerMaxW calibration reproduces the live 25 W reading (5000 mV * 5 A). */
    assert(qfcp_calc_power_max_w(4565000, 1, 5000000, 1, 2062000, 1,
                                 5000000, 1, 2204000, 1) == 25U);
}

/* ------------------------------------------------------------------------- */
/* 12. v2.5.1.0 live-silicon regression: stuck bypass_active -> FCC 0/0       */
/* ------------------------------------------------------------------------- */
static void test_live_fcc_zero_regression(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    /* Exact captured steady state: 5V @ 4565 mV / 2062 mA, Vbat 4266 mV, Tbat 21 C,
     * AdapterType 8 (PD), PowerMaxW 25, EnableFastCharge 2, ceiling 2204 mA,
     * stuck bypass_active=1 -> AppliedFccMa=0 / TargetFccMa=0. */
    mk_state(&st, 1);
    st.hv_stage = FC_HV_FALLBACK_5V;
    st.hv_latched_off = 1;
    st.collapse_ceiling_ua = 2204000;
    st.applied_icl_ua = 2204000;
    st.applied_fcc_ua = 0;
    st.fcc_init = 1;
    st.bypass_active = 1;
    st.mode = FC_MODE_5V_HIGH;
    st.target_icl_ua = 2204000;
    st.target_fcc_ua = 0;
    st.pd_req_mv = 5000;

    mk_input(&in);
    in.enable_mode = 2;
    in.attach_polls = 6;
    in.temp_x100 = 2100;
    in.volt_uv = 4266000;
    in.curr_ua = -1800000;
    in.batt_status = 1;
    in.soc_x100 = 9700;            /* 97%: old clear gate required SOC < 95% */
    in.vbus_uv = 4565000;
    in.usb_adap_type = 8;
    in.usb_curr_max_ua = 5000000;
    in.usb_limit_ua = 2204000;
    in.power_max_w = 25U;

    step(&st, &in, &out);
    assert(st.bypass_active == 0);         /* was stuck at 1 in v2.5.0.0 */
    assert(out.set_fcc_ua == 3000000);     /* 5V high FCC 3000 mA actually sent */
    assert(st.applied_fcc_ua == 3000000);
    assert(st.target_fcc_ua == 3000000);
    assert(st.target_icl_ua == 2000000);   /* 18W cap clamps 2204 -> 2000 mA */
    assert(st.applied_icl_ua == 2000000);
    assert(out.set_icl_ua == 2000000);
    assert(st.mode == FC_MODE_5V_HIGH);
    assert(st.pd_req_mv == 5000);
    assert(st.hv_latched_off == 1);

    /* Stale FULL status at Vbat=4266 mV also clears the latch (was sticky). */
    st.bypass_active = 1;
    in.batt_status = 4;
    in.soc_x100 = 10000;
    step(&st, &in, &out);
    assert(st.bypass_active == 0);
    assert(st.target_fcc_ua == 3000000);

    /* A genuinely full pack (FULL, Vbat 4330 mV >= 4300) still inhibits FCC. */
    st.bypass_active = 1;
    in.volt_uv = 4330000;
    in.soc_x100 = 10000;
    in.batt_status = 4;
    step(&st, &in, &out);
    assert(st.bypass_active == 1);
    assert(st.target_fcc_ua == 0);
    assert(out.set_fcc_ua == 0);

    /* SOC drop below 98% releases the full-charge tail even at 4400 mV. */
    in.volt_uv = 4400000;
    in.soc_x100 = 9700;
    in.batt_status = 1;
    step(&st, &in, &out);
    assert(st.bypass_active == 0);
    assert(st.target_fcc_ua > 0);

    /* --- Driver runtime EnableFastCharge change (2 -> 1): fc_evaluate clears
     * hv_latched_off / collapse_ceiling_ua / FALLBACK stage and kicks fast
     * polling, so 9V/27W re-negotiates immediately without unplugging. --- */
    st.bypass_active = 0;
    st.hv_latched_off = 0;
    st.collapse_ceiling_ua = 0;
    st.hv_stage = FC_HV_IDLE;
    st.hv_wait_polls = 0;
    in.enable_mode = 1;
    in.volt_uv = 4266000;
    in.batt_status = 1;
    in.soc_x100 = 9700;
    in.vbus_uv = 4565000;

    step(&st, &in, &out);                  /* IDLE -> DROP_ICL */
    assert(st.hv_stage == FC_HV_DROP_ICL);
    assert(out.set_icl_ua == 500000);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);                  /* DROP_ICL -> WAIT_9V, request 9V */
    assert(st.hv_stage == FC_HV_WAIT_9V);
    assert(out.set_pd_mv == 9000);
    assert(st.pd_req_mv == 9000);
    in.vbus_uv = 9000000;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.pd_req_mv == 9000);
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);
    assert(out.boost27_active == 1);
    assert(st.hv_latched_off == 0);
}

/* ------------------------------------------------------------------------- */
/* 13. v2.5.1.0: FCC active in 9V (4000 mA) / 5V high (3000 mA) + Vbat taper */
/* ------------------------------------------------------------------------- */
static void test_fcc_targets_and_taper(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    /* 9V active at Vbat 4000 mV: FCC 4000 mA actively applied. */
    fresh_active_3000(&st, &in, &out);
    assert(st.target_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);

    /* 1S Vbat FCC taper curve. */
    assert(qfcp_vbat_max_fcc_ma(4000) == 4000U);
    assert(qfcp_vbat_max_fcc_ma(4299) == 4000U);
    assert(qfcp_vbat_max_fcc_ma(4300) == 4000U);
    assert(qfcp_vbat_max_fcc_ma(4375) == 2750U);
    assert(qfcp_vbat_max_fcc_ma(4449) == 1516U);
    assert(qfcp_vbat_max_fcc_ma(4450) == 1500U);
    assert(qfcp_vbat_max_fcc_ma(4460) == 1500U);

    /* 4375 mV in 9V active: ICL 2450 mA and FCC tapered to 2750 mA, sent. */
    fresh_active_3000(&st, &in, &out);
    in.volt_uv = 4375000;
    step(&st, &in, &out);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_fcc_ua == 2750000);
    assert(st.applied_fcc_ua == 2750000);
    assert(out.set_fcc_ua == 2750000);

    /* PD 5V high (HV latched off): FCC target 3000 mA actively sent. */
    mk_state(&st, 1);
    st.hv_latched_off = 1;
    st.hv_stage = FC_HV_FALLBACK_5V;
    mk_input(&in);
    in.usb_adap_type = 8;
    in.vbus_uv = 5000000;
    in.usb_limit_ua = 500000;
    in.power_max_w = 25U;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.mode == FC_MODE_5V_HIGH);
    assert(st.pd_req_mv <= 5000);
    assert(out.set_pd_mv != 9000);
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_fcc_ua == 3000000);
    assert(st.applied_fcc_ua == 3000000);
    assert(out.boost27_active == 0);

    /* Mode 2 (18W cap) keeps FCC 4000 mA in 9V but ICL <= 2000 mA. */
    mk_state(&st, 1);
    mk_input(&in);
    in.enable_mode = 2;
    drive_to_active_9v(&st, &in, &out);
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        assert(out.set_icl_ua <= 2000000);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.target_icl_ua == 2000000);
    assert(st.target_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);
}

/* ------------------------------------------------------------------------- */
/* 14. v2.5.2.0: 80% enter hardware bypass keeps USB input active & FCC = 0   */
/* ------------------------------------------------------------------------- */
static void test_charge_limit_enter_keep_usb_active(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    /* --- PD 9V/3A active path: entering bypass at exactly 80.00% ------------ */
    fresh_active_3000(&st, &in, &out);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.pd_req_mv == 9000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.applied_fcc_ua == 4000000);

    in.soc_x100 = 8000;
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.charge_limit_bypass_once = 0;
    step(&st, &in, &out);
    assert(out.charge_limit_changed == 1);
    assert(out.charge_limit_active == 1);
    assert(st.charge_limit_active == 1);
    /* FCC forced to 0 (battery charging cut)... */
    assert(st.target_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(out.set_fcc_ua == 0);
    /* ...while USB input stays fully active: PD 9V + 3A ICL + CHARGER_EN kept. */
    assert(out.set_pd_mv == -1);
    assert(out.set_icl_ua == -1);
    assert(out.set_charger_en == -1);
    assert(out.suspend_charger == 0);
    assert(st.pd_req_mv == 9000);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(out.boost27_active == 1);

    /* Steady hold at 80%: zero reconfigures, charger keeps feeding VPH_PWR. */
    in.usb_limit_ua = 3000000;
    for (i = 0; i < 6; i++) {
        step(&st, &in, &out);
        assert(out.charge_limit_changed == 0);
        assert(out.set_fcc_ua == -1);
        assert(out.set_icl_ua == -1);
        assert(out.set_pd_mv == -1);
        assert(out.set_charger_en == -1);
        assert(st.applied_icl_ua == 3000000);
        assert(st.applied_fcc_ua == 0);
        assert(st.mode == FC_MODE_PD_9V);
        assert(st.charge_limit_active == 1);
    }

    /* --- PD 5V high-current path (HV latched off): ICL 3000 mA kept, FCC=0 --- */
    mk_state(&st, 1);
    st.hv_latched_off = 1;
    st.hv_stage = FC_HV_FALLBACK_5V;
    mk_input(&in);
    in.usb_adap_type = 8;
    in.vbus_uv = 5000000;
    in.usb_limit_ua = 500000;
    in.power_max_w = 25U;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(st.mode == FC_MODE_5V_HIGH);
    assert(st.applied_icl_ua == 3000000);
    assert(st.applied_fcc_ua == 3000000);
    in.soc_x100 = 8200;
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    step(&st, &in, &out);
    assert(out.charge_limit_changed == 1);
    assert(st.charge_limit_active == 1);
    assert(out.set_fcc_ua == 0);
    assert(out.set_icl_ua == -1);
    assert(out.set_pd_mv == -1 || out.set_pd_mv == 5000);
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.mode == FC_MODE_5V_HIGH);
    assert(st.pd_req_mv <= 5000);

    /* --- EnableFastCharge=0 legacy 5V mode: only FCC=0, ICL untouched -------- */
    fresh_active_3000(&st, &in, &out);
    in.enable_mode = 0;
    in.soc_x100 = 8200;
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    step(&st, &in, &out);
    assert(st.mode == FC_MODE_IDLE_5V);
    assert(out.set_pd_mv == 5000);
    assert(out.set_fcc_ua == 0);
    assert(out.set_icl_ua == -1);
    assert(st.applied_icl_ua == 3000000); /* USB input untouched in legacy mode */
    assert(st.applied_fcc_ua == 0);
    assert(st.target_fcc_ua == 0);
    assert(st.charge_limit_active == 1);

    /* Legacy mode release at rearm restores FCC <= 4000 mA. */
    in.soc_x100 = 7700;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);
    assert(out.set_icl_ua == -1);
    assert(st.applied_icl_ua == 3000000);
}

/* ------------------------------------------------------------------------- */
/* 15. v2.5.2.0: 79%/78% hysteresis hold, 77% re-arm resumes FCC              */
/* ------------------------------------------------------------------------- */
static void test_charge_limit_hysteresis(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;

    fresh_active_3000(&st, &in, &out);
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.charge_limit_bypass_once = 0;
    in.soc_x100 = 8000;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(st.applied_fcc_ua == 0);

    /* 79.99%, 79%, 78%, 77.01%: hysteresis holds bypass active (no FCC resume). */
    in.soc_x100 = 7999;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 0);
    assert(out.set_fcc_ua == -1);
    assert(st.applied_fcc_ua == 0);

    in.soc_x100 = 7900;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 0);
    assert(out.set_fcc_ua == -1);
    assert(st.applied_fcc_ua == 0);
    assert(st.applied_icl_ua == 3000000);
    assert(st.pd_req_mv == 9000);
    assert(st.mode == FC_MODE_PD_9V);

    in.soc_x100 = 7800;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 0);
    assert(out.set_fcc_ua == -1);
    assert(st.applied_fcc_ua == 0);
    assert(out.set_icl_ua == -1);
    assert(st.applied_icl_ua == 3000000);

    in.soc_x100 = 7701;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 0);
    assert(st.applied_fcc_ua == 0);

    /* Exactly 77.00%: re-arm -> active clears, normal 4000 mA FCC resumes. */
    in.soc_x100 = 7700;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(out.charge_limit_changed == 1);
    assert(out.charge_limit_active == 0);
    assert(out.set_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);
    assert(st.target_fcc_ua == 4000000);
    assert(out.set_icl_ua == -1);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.pd_req_mv == 9000);
    assert(st.mode == FC_MODE_PD_9V);

    /* 78%/79% after release must NOT re-enter (prevents chatter at boundary). */
    in.soc_x100 = 7800;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(out.charge_limit_changed == 0);
    assert(out.set_fcc_ua == -1);
    assert(st.applied_fcc_ua == 4000000);
    in.soc_x100 = 7999;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(st.applied_fcc_ua == 4000000);

    /* 80.00% again: re-enters bypass, FCC cut to 0, ICL/9V still active. */
    in.soc_x100 = 8000;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.applied_icl_ua == 3000000);
    assert(st.pd_req_mv == 9000);

    /* soc_valid=0: inactive latch never enters; active latch never releases. */
    in.soc_valid = 0;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(st.applied_fcc_ua == 0);
    mk_state(&st, 1);
    mk_input(&in);
    drive_to_active_9v(&st, &in, &out);
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.soc_x100 = 9500;
    in.soc_valid = 0;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(st.applied_fcc_ua == 4000000);
    assert(out.set_fcc_ua == -1);
}

/* ------------------------------------------------------------------------- */
/* 16. v2.5.2.0: BypassOnce=1 immediate 100% resume; Enable=0 clear           */
/* ------------------------------------------------------------------------- */
static void test_charge_limit_bypass_once_and_disable(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i;

    fresh_active_3000(&st, &in, &out);
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.charge_limit_bypass_once = 0;
    in.soc_x100 = 8000;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(st.applied_fcc_ua == 0);
    assert(st.applied_icl_ua == 3000000);

    /* Flip one-time override: clears latch immediately and resumes 4 A FCC. */
    in.charge_limit_bypass_once = 1;
    step(&st, &in, &out);
    assert(out.charge_limit_changed == 1);
    assert(st.charge_limit_active == 0);
    assert(out.charge_limit_active == 0);
    assert(out.set_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);
    assert(st.target_fcc_ua == 4000000);
    assert(out.set_icl_ua == -1);
    assert(st.applied_icl_ua == 3000000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.pd_req_mv == 9000);

    /* Charges through 85% / 90% / 95% / 99% without re-engaging while once=1. */
    for (i = 0; i < 4; i++) {
        static const int32_t socs[] = { 8500, 9000, 9500, 9900 };
        in.soc_x100 = socs[i];
        step(&st, &in, &out);
        assert(st.charge_limit_active == 0);
        assert(out.charge_limit_changed == 0);
        assert(st.applied_fcc_ua == 4000000);
        assert(st.target_fcc_ua == 4000000);
        assert(out.set_fcc_ua == -1);
        assert(st.applied_icl_ua == 3000000);
        assert(st.pd_req_mv == 9000);
    }

    /* Clearing the override while still plugged above 80% re-engages bypass. */
    in.charge_limit_bypass_once = 0;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.applied_icl_ua == 3000000);

    /* ChargeLimitEnable=0: clears immediately and resumes normal FCC. */
    in.soc_x100 = 8000;
    in.charge_limit_enable = 0;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);
    assert(out.set_icl_ua == -1);
    assert(st.applied_icl_ua == 3000000);
    assert(st.pd_req_mv == 9000);

    /* Re-enable at 80% enters bypass again; at 79% does not until 80%. */
    in.charge_limit_enable = 1;
    in.charge_limit_bypass_once = 0;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.set_fcc_ua == 0);
    in.charge_limit_enable = 0;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    in.soc_x100 = 7900;
    in.charge_limit_enable = 1;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(out.set_fcc_ua == -1);
    assert(st.applied_fcc_ua == 4000000);
}

/* ------------------------------------------------------------------------- */
/* 17. v2.5.2.0: unplug auto-reset BypassOnce 1->0 + active latch clear       */
/* ------------------------------------------------------------------------- */
static void test_charge_limit_unplug_auto_reset(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int32_t mirror = 1;
    int32_t need = 0;

    /* Plugged with one-time override: charges normally at 90% (no bypass). */
    fresh_active_3000(&st, &in, &out);
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.charge_limit_bypass_once = 1;
    in.soc_x100 = 9000;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(st.applied_fcc_ua == 4000000);
    assert(out.set_fcc_ua == -1);

    /* USB Attached -> Detached: helper flags registry write, clears mirror 1->0
     * and clears the active latch. */
    need = qfcp_charge_limit_on_unplug(&st.charge_limit_active, &mirror);
    assert(need == 1);
    assert(mirror == 0);
    assert(st.charge_limit_active == 0);

    /* Next plug-in (mirror now 0 = registry ChargeLimitBypassOnce=0) at 90%:
     * limit re-engages immediately, FCC=0, USB input stays active. */
    in.charge_limit_bypass_once = mirror;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.applied_icl_ua == 3000000);
    assert(st.pd_req_mv == 9000);

    /* Unplug while active with BypassOnce already 0: no registry write, latch
     * cleared; re-plug at 78% (below 80%) charges normally until 80%. */
    mirror = 0;
    need = qfcp_charge_limit_on_unplug(&st.charge_limit_active, &mirror);
    assert(need == 0);
    assert(mirror == 0);
    assert(st.charge_limit_active == 0);

    in.soc_x100 = 7800;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(st.applied_fcc_ua == 4000000);
    in.soc_x100 = 8000;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.set_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.applied_icl_ua == 3000000);

    /* Unplug while latched at 78% (inside hysteresis band): latch cleared so
     * re-plug at 78% does NOT bypass until SOC reaches 80%. */
    in.soc_x100 = 7800;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    need = qfcp_charge_limit_on_unplug(&st.charge_limit_active, &mirror);
    assert(need == 0);
    assert(st.charge_limit_active == 0);
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(st.applied_fcc_ua == 4000000);

    /* Synthetic helper contract: both set -> returns 1, clears both. */
    {
        int32_t act = 1, once = 1;
        need = qfcp_charge_limit_on_unplug(&act, &once);
        assert(need == 1);
        assert(act == 0);
        assert(once == 0);
    }
}

/* ------------------------------------------------------------------------- */
/* 18. v2.5.2.0: thermal suspend priority over bypass + recovery to bypass    */
/* ------------------------------------------------------------------------- */
static void test_charge_limit_thermal_priority(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    int i, max_fcc_set = -1;

    /* Same-step: SOC hits 80% AND temp hits 53 C -> thermal suspend wins:
     * CHARGER_EN=0, ICL=500 mA, FCC=0, 5V drop. */
    fresh_active_3000(&st, &in, &out);
    in.soc_x100 = 8000;
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.temp_x100 = 5300;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 1);
    assert(st.thermal_suspended == 1);
    assert(out.thermal_changed == 1);
    assert(out.suspend_charger == 1);
    assert(out.set_charger_en == 0);
    assert(out.set_pd_mv == 5000);
    assert(out.set_icl_ua == 500000);
    assert(out.set_fcc_ua == 0);
    assert(st.target_icl_ua == 500000);
    assert(st.target_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.mode == FC_MODE_IDLE_5V);

    /* Active bypass then >=53 C: thermal suspend still forces 500 mA ICL /
     * CHARGER_EN=0, never a normal 3 A ICL or FCC resume. */
    fresh_active_3000(&st, &in, &out);
    in.soc_x100 = 8000;
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.temp_x100 = 2500;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(st.applied_fcc_ua == 0);
    in.temp_x100 = 5300;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 1);
    assert(out.suspend_charger == 1);
    assert(out.set_charger_en == 0);
    assert(out.set_icl_ua == 500000);
    assert(out.set_fcc_ua <= 0);
    assert(st.target_icl_ua == 500000);
    assert(st.target_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.charge_limit_active == 1);
    assert(st.mode == FC_MODE_IDLE_5V);

    /* <0 C cold suspend likewise takes priority over active bypass. */
    fresh_active_3000(&st, &in, &out);
    in.soc_x100 = 8000;
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    in.temp_x100 = -50;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 1);
    assert(out.set_charger_en == 0);
    assert(out.set_icl_ua == 500000);
    assert(out.set_fcc_ua <= 0);
    assert(st.target_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.charge_limit_active == 1);

    /* Recovery at 25 C: charger resumes, 9V/3A re-negotiates, charge limit stays
     * active so FCC remains 0 throughout the ramp (never > 0 at 80% SOC). */
    in.temp_x100 = 2500;
    in.charger_enabled = 0;
    in.vbus_uv = 5000000;
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(st.thermal_suspended == 0);
    assert(out.thermal_changed == 1);
    assert(out.set_charger_en == 1);
    assert(st.hv_stage == FC_HV_DROP_ICL);
    assert(out.set_icl_ua == 500000);
    in.usb_limit_ua = 500000;
    step(&st, &in, &out);
    assert(st.hv_stage == FC_HV_WAIT_9V);
    assert(out.set_pd_mv == 9000);
    in.vbus_uv = 9000000;
    for (i = 0; i < 8; i++) {
        step(&st, &in, &out);
        if (out.set_fcc_ua > max_fcc_set) max_fcc_set = out.set_fcc_ua;
        if (out.set_icl_ua >= 0) in.usb_limit_ua = out.set_icl_ua;
    }
    assert(max_fcc_set <= 0);
    assert(st.hv_stage == FC_HV_ACTIVE_9V);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.pd_req_mv == 9000);
    assert(st.applied_icl_ua == 3000000);
    assert(st.target_icl_ua == 3000000);
    assert(st.applied_fcc_ua == 0);
    assert(st.target_fcc_ua == 0);
    assert(st.charge_limit_active == 1);
    assert(st.thermal_suspended == 0);
}

/* ------------------------------------------------------------------------- */
/* 19. v2.5.2.0: ChargeLimitPercent clamp 60..95 + per-limit enter/rearm      */
/* ------------------------------------------------------------------------- */
static void test_charge_limit_percent_clamp(void) {
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;

    assert(qfcp_clamp_charge_limit_pct(0) == 60);
    assert(qfcp_clamp_charge_limit_pct(59) == 60);
    assert(qfcp_clamp_charge_limit_pct(60) == 60);
    assert(qfcp_clamp_charge_limit_pct(61) == 61);
    assert(qfcp_clamp_charge_limit_pct(80) == 80);
    assert(qfcp_clamp_charge_limit_pct(95) == 95);
    assert(qfcp_clamp_charge_limit_pct(96) == 95);
    assert(qfcp_clamp_charge_limit_pct(1000) == 95);

    /* Raw 50 clamps to 60: enters at 60.00%, rearm at 57.00%. */
    fresh_active_3000(&st, &in, &out);
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 50;
    in.soc_x100 = 5999;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(st.applied_fcc_ua == 4000000);
    in.soc_x100 = 6000;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    in.soc_x100 = 5800;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(st.applied_fcc_ua == 0);
    in.soc_x100 = 5701;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    in.soc_x100 = 5700;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);

    /* Raw 200 clamps to 95: enters at 95.00% (Vbat 4.0 V so 9V stays allowed),
     * rearm at 92.00%. */
    fresh_active_3000(&st, &in, &out);
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 200;
    in.soc_x100 = 9499;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(st.applied_fcc_ua == 4000000);
    in.soc_x100 = 9500;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 0);
    assert(st.applied_fcc_ua == 0);
    assert(st.applied_icl_ua == 3000000);
    assert(st.pd_req_mv == 9000);
    in.soc_x100 = 9201;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 1);
    assert(st.applied_fcc_ua == 0);
    in.soc_x100 = 9200;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(out.charge_limit_changed == 1);
    assert(out.set_fcc_ua == 4000000);
    assert(st.applied_fcc_ua == 4000000);
    assert(st.mode == FC_MODE_PD_9V);
    assert(st.pd_req_mv == 9000);
}

/* 20. v2.6.0.0: Win11 Smart Charging heart flag: 1 only when                  */
/*     ChargeLimitEnable != 0 && ChargeLimitBypassOnce == 0 (independent of   */
/*     the SOC hysteresis latch, so the heart appears immediately when        */
/*     protection is enabled and clears on disable / BypassOnce override).    */
static void test_smart_charge_flag(void) {
    assert(qfcp_smart_charge_flag(0, 0) == 0U);
    assert(qfcp_smart_charge_flag(0, 1) == 0U);
    assert(qfcp_smart_charge_flag(1, 0) == 1U);
    assert(qfcp_smart_charge_flag(1, 1) == 0U);
    assert(qfcp_smart_charge_flag(-1, 0) == 1U);
    assert(qfcp_smart_charge_flag(2, 0) == 1U);
    assert(qfcp_smart_charge_flag(1, 2) == 0U);

    /* Enabled at 50% SOC (active latch not yet entered) still reports heart=1. */
    QFCP_STATE st;
    QFCP_INPUT in;
    QFCP_OUT out;
    mk_state(&st, 1);
    mk_input(&in);
    in.charge_limit_enable = 1;
    in.charge_limit_percent = 80;
    in.charge_limit_bypass_once = 0;
    in.soc_x100 = 5000;
    step(&st, &in, &out);
    assert(st.charge_limit_active == 0);
    assert(qfcp_smart_charge_flag(in.charge_limit_enable, in.charge_limit_bypass_once) == 1U);

    /* Protection OFF or one-time 100% override clears the heart flag. */
    in.charge_limit_enable = 0;
    step(&st, &in, &out);
    assert(qfcp_smart_charge_flag(in.charge_limit_enable, in.charge_limit_bypass_once) == 0U);
    in.charge_limit_enable = 1;
    in.charge_limit_bypass_once = 1;
    step(&st, &in, &out);
    assert(qfcp_smart_charge_flag(in.charge_limit_enable, in.charge_limit_bypass_once) == 0U);
}

int main(void) {
    test_9v_hard_cap_and_fuzz();
    printf("[PASS] 1. 9V hard cap + 30000-step invariant sweep\n");
    test_vbus_ovp_latch();
    printf("[PASS] 2. 10.2V VBUS OVP latch\n");
    test_vbat_taper_and_fault();
    printf("[PASS] 3. 1S Vbat 4299/4300/4450/4500 mV taper & fault latch\n");
    test_2s_guard_abort();
    printf("[PASS] 4. 2S Vbat >= 5000 mV abort guard\n");
    test_thermal_hysteresis();
    printf("[PASS] 5. Thermal hysteresis 0/5-10/10-38/38-43/43-45/>=53C + 40C resume\n");
    test_sc8547_not_ready_blocks_9v();
    printf("[PASS] 6. Sc8547Ready==0 blocks 9V, 5V DCP lifts to 3A\n");
    test_vbus_collapse_ceiling();
    printf("[PASS] 7. Active-9V cable droop tier stays 9V vs true brownout (<7400mV) drops 5V\n");
    test_enable_fastcharge_modes();
    printf("[PASS] 8. EnableFastCharge==0 legacy revert & ==2 18W cap\n");
    test_powermax_ramp();
    printf("[PASS] 9. PowerMaxW=18 stays 2A vs 45W ramps 500..3000 mA\n");
    test_qc_and_dcp();
    printf("[PASS] 10. QC 9V <=2A & DCP QC detect gating\n");
    test_powermax25_boost_gate();
    printf("[PASS] 11. PowerMaxW=25/22W boost gate, charger cap, 8-poll WAIT_9V\n");
    test_live_fcc_zero_regression();
    printf("[PASS] 12. Live regression: bypass_active stuck->FCC 0/0 fixed, mode 2->1 re-arm\n");
    test_fcc_targets_and_taper();
    printf("[PASS] 13. FCC active 9V 4000 mA / 5V high 3000 mA + Vbat taper\n");
    test_charge_limit_enter_keep_usb_active();
    printf("[PASS] 14. 80%% enter bypass: ICL/USB input stays active, FCC=0 (9V/5V/legacy)\n");
    test_charge_limit_hysteresis();
    printf("[PASS] 15. 79%%/78%% hysteresis hold, 77%% re-arm resumes FCC\n");
    test_charge_limit_bypass_once_and_disable();
    printf("[PASS] 16. ChargeLimitBypassOnce=1 immediate 100%% resume, Enable=0 clears\n");
    test_charge_limit_unplug_auto_reset();
    printf("[PASS] 17. unplug auto-reset ChargeLimitBypassOnce 1->0 + latch clear\n");
    test_charge_limit_thermal_priority();
    printf("[PASS] 18. thermal suspend priority over bypass + recovery back into bypass\n");
    test_charge_limit_percent_clamp();
    printf("[PASS] 19. ChargeLimitPercent clamp 60..95 + per-limit enter/rearm edges\n");
    test_smart_charge_flag();
    printf("[PASS] 20. Win11 Smart Charging heart flag (enable && !bypass_once)\n");
    printf("ALL FAST-CHARGE POLICY TESTS PASSED (ASan+UBSan clean)\n");
    return 0;
}