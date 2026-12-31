/*
 * qcompower_fc_policy.h - Pure fast-charge safety policy for QcomPower v2.6.3.0
 *
 * Shared verbatim between the production kernel driver (CaihongAdspOtg.c) and
 * the host ASan+UBSan interlock test suite (tests/test_fastcharge_host.c).
 * No OS / libc dependencies: only <stdint.h> and deterministic integer math.
 *
 * v2.6.3.0 high-power 45W/65W/67W PD/PPS ramp + S0ix Smart Charging resilience:
 *   A. qfcp_smart_charge_should_push() / qfcp_smart_charge_usb_edge() /
 *      qfcp_is_power_resume() encode the native Win11 24H2 Smart Charging
 *      indicator re-assert contract: BatteryClassUpdateData (Version=1,
 *      Flags bit 0) is pushed on state edges, and forcibly re-asserted on D0
 *      power resume (S0ix wake) and USB plug/unplug transitions while
 *      ChargeLimitEnable==1 && ChargeLimitBypassOnce==0.
 *   B. High-power 45W+ PD/PPS adapters at 9 V no longer linger at the 1500 mA
 *      AICL droop floor: once 9V is active with VBUS stable >= 8.1 V and zero
 *      collapse, a latched droop ceiling is conservatively probed back up
 *      (+250 mA after 12 clean polls, any new droop re-latches immediately),
 *      the non-boost branch derives its cap from PowerMaxW/9 instead of a
 *      stale low USB_CURR_MAX, and 65W/67W-class adapters use a clean
 *      1000 mA step ramp. AICL droop protection, thermal derating and 80%
 *      hardware bypass charging (FCC=0, USB input kept active) are preserved.
 *
 * v2.5.2.0 battery health protection + PM8550B hardware system bypass power:
 *   A. Pure charge-limit state machine st->charge_limit_active, driven by the
 *      registry-polled inputs ChargeLimitEnable / ChargeLimitPercent /
 *      ChargeLimitBypassOnce (HKLM\...\QcomPower\Parameters, zero reboot):
 *        - ChargeLimitEnable == 1 && ChargeLimitBypassOnce == 0:
 *            limitPct = clamp(ChargeLimitPercent, 60, 95) (default 80)
 *            rearmPct = limitPct - 3 (3% hysteresis, e.g. 77% for 80%)
 *            enters when soc_valid && soc_x100 >= limitPct * 100
 *            holds until soc_x100 <= rearmPct * 100, enable=0 or bypass_once=1.
 *        - While active: USB input stays fully active (normal PD 9V/5V voltage
 *          request and normal ICL 2000..3000 mA are preserved); ONLY battery
 *          charge current FCC is forced to 0 (out->set_fcc_ua = 0). The PM8550B
 *          charger path therefore feeds VPH_PWR directly from the USB adapter
 *          (true hardware system bypass power, NOT USB input suspend), so even
 *          a 27 W gaming load runs off the charger instead of the battery.
 *        - ChargeLimitEnable == 0 or ChargeLimitBypassOnce == 1 clears
 *          charge_limit_active immediately and normal FCC (up to 4000 mA)
 *          resumes for a full charge to 100%.
 *        - Thermal suspend (<0 C / invalid / >=53 C) still runs first and keeps
 *          absolute priority (CHARGER_EN=0, ICL 500 mA, FCC=0).
 *   B. qfcp_charge_limit_on_unplug() implements the one-time override auto-reset
 *      contract used by CaihongAdspOtg.c on USB Attached->Detached: clears the
 *      active bypass latch and the bypass-once mirror, returning 1 when the
 *      registry ChargeLimitBypassOnce value must be written back to 0.
 *
 * v2.6.0.0 Win11 Smart Charging Heart (isBatteryChargeLimitingFlag):
 *   qfcp_smart_charge_flag() computes the desired battc.sys ChargeLimitState
 *   flag solely from the ChargeLimit policy inputs: 1 when ChargeLimitEnable
 *   is non-zero AND ChargeLimitBypassOnce is zero (protection armed, so the
 *   Win11 heart appears immediately, independent of the SOC hysteresis latch),
 *   and 0 when protection is off or a one-time 100% override is active.
 *
 * v2.5.1.0 live-silicon fixes (HKLM\...\QcomPower\State capture: UsbVoltMv=4565,
 * UsbCurrMa=2062, BattVoltMv=4266, BattTempDeciC=210, AdapterType=8, PowerMaxW=25,
 * EnableFastCharge=2, AppliedIclMa=2204, AppliedFccMa=0, TargetFccMa=0,
 * PdRequestedMv=5000, WrapCeiling=2204):
 *   A. Active-9V UV split into two tiers (real USB-C cable IR droop is ~0.6-1.0 V
 *      at 2..3 A: 8424 mV @ 1.87 A -> ~7900-8100 mV @ 2.6 A):
 *        - mild cable droop 7500 <= VBUS < 8000 mV: AICL-style ICL step-down of
 *          250 mA (floor 1500 mA), latch collapse_ceiling_ua, STAY AT 9V;
 *        - true brownout VBUS < 7400 mV (or VBUS_COLLAPSE at the 1500 mA floor):
 *          step ICL down, drop cleanly to 5 V, latch hv_latched_off.
 *      FC_HV_WAIT_9V timeout raised 4 -> 8 polls for slower PD/PPS negotiation.
 *   B. >2 A boost eligibility lowered from PowerMaxW >= 27 to
 *      PowerMaxW >= 22 || UsbCurrMax >= 2.5 A (25 W-class adapters qualify);
 *      9 V target ICL = min(3000 mA, Vbat taper, charger cap) where charger cap
 *      respects UsbCurrMax >= 2 A, else (PowerMaxW * 1000) / 9 clamped 2000..3000.
 *   C. Full-charge tail latch (bypass_active) clear fixed: v2.5.0.0 required
 *      SOC < 95% AND Vbat < 4300 mV to clear, deadlocking packs resting at
 *      95..99% SOC with Vbat=4266 mV and FCC stuck at 0. Now clears as soon as
 *      Vbat < 4300 mV or SOC < 98% (or Vbat invalid); FCC targets are active in
 *      both 5 V high (3000 mA) and 9 V (4000 mA), tapered by Vbat & temperature.
 *
 * OPD2404 (SM8650 PM8550B main buck + dual SC8547A, no VOOCPHY) verified limits
 * from device_dump/sysinfo/live.dts (read-only evidence):
 *   - live.dts:14856 battery_charger qcom,thermal-mitigation max = 0x2dc6c0 uA
 *     = 3,000,000 uA -> PM8550B main buck USB ICL hard ceiling = 3000 mA.
 *   - live.dts:35046 oplus,wired oplus_spec,vbus_ov_thr_mv = 0x27d8 = 10200 mV
 *     -> hard VBUS OVP latch threshold.
 *   - live.dts:35035/35036 oplus_spec,pd-iclmax-ma / qc-iclmax-ma = 0x7d0
 *     = 2000 mA -> stock PD/QC 18 W cap; v2.5.0.0 experimentally lifts PD 9V
 *     to 3000 mA / 27 W only under every strict interlock below.
 *   - live.dts:35039-35041 oplus_spec,led_on-fccmax-ma / fccmax-ma-lv/hv
 *     max = 0xfa0 = 4000 mA -> 1S pack FCC ceiling stays 4000 mA (DTS does not
 *     authorize 5000 mA; 0x240e = 9230 mAh min / 9510 mAh typical 1S pack).
 *   - live.dts:35045 oplus_spec,fv-mv ... 0x1167 = 4455 mV normal float;
 *     0x1022 = 4130 mV warm float; live.dts:35073 vbatt-ov-thr-mv = 0x11f8
 *     = 4600 mV (we latch HV off at >= 4500 mV, well before hardware OVP).
 *   - live.dts:34972 oplus,batt_capacity_mah = 0x240e (9230 mAh min / 9510 mAh
 *     typical 1S pack).
 *   - live.dts:35062 oplus_spec,batt-them-thr = <0xffffff9c 0x00 0x32 0x78
 *     0xa0 0x1c2 0x212> = -10 / 0 / 5 / 12 / 16 / 45 / 53 degC; v2.5.0.0 adds a
 *     stricter 38.0 C exit / 36.0 C re-arm hysteresis guard for >2 A 27 W.
 *
 * NON-NEGOTIABLE HARDWARE SAFETY RULES ENFORCED HERE:
 *   1. PD/QC voltage requests are ONLY 0 (detect/off), 5000 mV, or 9000 mV.
 *      Never request > 9000 mV. VBUS > 10200 mV latches HV off for the session.
 *   2. ICL is hard-clamped to <= 3000 mA and FCC to <= 4000 mA. Step-up above
 *      2000 mA is allowed ONLY for USB-PD 9 V active with:
 *        EnableFastCharge == 1, Sc8547Ready == 1, FastChargeMode == PD_9V,
 *        7400 <= VBUS <= 10200 mV (>= 8000 mV for >2 A boost ramp), charger
 *        advertises >= 22 W or UsbCurrMax >= 2.5 A, 10.0 C <= Tbat < 38.0 C
 *        with 38.0/36.0 C hysteresis, Vbat < 4300 mV (4300..4450 mV tapers back
 *        to 2000 mA, >= 4450 mV drops 9 V to 5 V, >= 4500 mV fault-latches HV
 *        off, >= 5000 mV aborts for 2S guard), and zero droop ceiling.
 *        Active-9V cable droop 7500..8000 mV steps ICL down 250 mA (floor
 *        1500 mA) and STAYS at 9 V with the latched ceiling; only < 7400 mV (or
 *        VBUS_COLLAPSE at the 1500 mA floor) is a true brownout that drops to 5 V
 *        and latches HV off.
 *   3. Thermal bands: <0 C suspend; 5..10 C 5 V 2 A shoulder; 10..38 C 9 V/3 A
 *      27 W; 38..43 C 9 V/2 A 18 W; 43..45 C 5 V 2 A; 45..53 C 5 V 1.2 A;
 *      >= 53 C thermal suspend, resume only 2..40 C.
 *   4. Never enables VOOCPHY or 2:1 charge-pump bypass (CaihongSc8547.c keeps
 *      SC8547A reg 0x2B = 0x00 with dual-side readback verification).
 */
#ifndef QCOMPOWER_FC_POLICY_H
#define QCOMPOWER_FC_POLICY_H

#include <stdint.h>

/* Export mode values (FastChargeMode registry DWORD; keep 2 = PD-9V for UI). */
#define FC_MODE_IDLE_5V     0
#define FC_MODE_5V_HIGH     1
#define FC_MODE_PD_9V       2
#define FC_MODE_QC_9V       3

/* HV stage machine values. */
#define FC_HV_IDLE          0
#define FC_HV_DROP_ICL      1
#define FC_HV_WAIT_9V       2
#define FC_HV_ACTIVE_9V     3
#define FC_HV_FALLBACK_5V   4

/* Volts / currents / power. */
#define QFCP_5V_MV                  5000
#define QFCP_9V_MV                  9000
#define QFCP_MAX_PD_VOLTAGE_MV      9000
#define QFCP_VBUS_OV_THR_MV         10200
#define QFCP_VBUS_UV_9V_MV          8200    /* v2.5.0.0 legacy UV; superseded below */
#define QFCP_VBUS_9V_MIN_MV         7800    /* minimum VBUS to ENTER active 9V */
#define QFCP_VBUS_DROOP_HI_MV       8000    /* active-9V VBUS below this = droop/UV */
#define QFCP_VBUS_DROOP_MIN_MV      7500    /* nominal lower edge of cable-droop band */
#define QFCP_VBUS_BROWNOUT_MV       7400    /* active-9V VBUS below this = brownout */
#define QFCP_ICL_DROOP_STEP_UA      250000  /* AICL-style fine step on mild droop */
#define QFCP_ICL_DROOP_FLOOR_UA     1500000 /* lowest ICL that still stays at 9V */
#define QFCP_HV_WAIT_POLLS          8       /* WAIT_9V timeout polls (was 4) */
#define QFCP_MAX_ICL_UA             3000000
#define QFCP_BOOST_THRESHOLD_UA     2000000
#define QFCP_LEGACY_ICL_UA          2000000
#define QFCP_MIN_ICL_UA             500000
#define QFCP_ICL_STEP_UA            500000
/* v2.6.3.0 high-power 45W/65W/67W PD/PPS ramp + anti-lingering recovery */
#define QFCP_POWER_45W              45U     /* 45W+ PD/PPS high-power class */
#define QFCP_POWER_FAST_RAMP_W      65U     /* 65/67W class: 1000 mA clean ramp step */
#define QFCP_HIGH_POWER_STEP_UA     1000000 /* 1 A step for 65W+ stable 9V ramp */
#define QFCP_VBUS_STABLE_MV         8100    /* stable-VBUS threshold for fast ramp/recovery */
#define QFCP_HIGH_POWER_RECOVER_POLLS 12    /* clean 9V polls before +250 mA AICL probe */
#define QFCP_RECOVER_STEP_UA        250000  /* conservative ceiling probe step */
#define QFCP_MAX_FCC_UA             4000000
#define QFCP_FCC_HV_UA              4000000
#define QFCP_FCC_5V_HIGH_UA         3000000
#define QFCP_FCC_TAPER_START_MV     4300
#define QFCP_POWER_27W              27U     /* legacy v2.5.0.0 gate (kept for reference) */
#define QFCP_POWER_BOOST_MIN_W      22U     /* v2.5.1.0 >2A boost power gate */
#define QFCP_USB_CURR_2500_UA       2500000
#define QFCP_USB_CURR_2000_UA       2000000
#define QFCP_USB_CURR_3A_UA         3000000

/* Thermal thresholds in 0.01 degC (matching live.dts & driver convention). */
#define QFCP_TEMP_INVALID_LO_C      (-1000)
#define QFCP_TEMP_INVALID_HI_C      8000
#define QFCP_TEMP_SUSPEND_LO_C      0
#define QFCP_TEMP_COLD_C            500     /* 5.0 C: 5 V shoulder begins */
#define QFCP_TEMP_HV_LO_C           1000    /* 10.0 C: 9 V starts */
#define QFCP_TEMP_BOOST_REARM_C     3600    /* 36.0 C: re-enter 27 W */
#define QFCP_TEMP_BOOST_EXIT_C      3800    /* 38.0 C: exit 27 W -> 18 W */
#define QFCP_TEMP_HV_REARM_C        4100    /* 41.0 C: HV hold re-arm */
#define QFCP_TEMP_HV_EXIT_C         4300    /* 43.0 C: exit 9 V -> 5 V */
#define QFCP_TEMP_5V_MAX_C          4500    /* 45.0 C: 5 V 2 A shoulder ends */
#define QFCP_TEMP_SUSPEND_HI_C      5300    /* 53.0 C: thermal suspend */
#define QFCP_TEMP_RESUME_MAX_C      4000    /* 40.0 C: resume ceiling */
#define QFCP_TEMP_RESUME_MIN_C      200     /* 2.0 C: resume floor */

/* 1S / 2S battery voltage thresholds in mV / uV. */
#define QFCP_VBAT_MIN_UV            2500000
#define QFCP_VBAT_MAX_UV            10000000
#define QFCP_VBAT_BOOST_MAX_MV      4300
#define QFCP_VBAT_TAPER_END_MV      4450
#define QFCP_VBAT_FULL_TAIL_MV      4420
#define QFCP_VBAT_FAULT_MV          4500
#define QFCP_VBAT_2S_GUARD_MV       5000
#define QFCP_FV_NORMAL_MV           4455
#define QFCP_FV_COLD_MV             4430
#define QFCP_FV_WARM_MV             4130

/* v2.5.2.0 battery health charge limit / PM8550B system bypass power. */
#define QFCP_CHARGE_LIMIT_DEFAULT_PCT 80
#define QFCP_CHARGE_LIMIT_MIN_PCT   60
#define QFCP_CHARGE_LIMIT_MAX_PCT   95
#define QFCP_CHARGE_LIMIT_HYST_PCT  3

/*
 * Pure persistent policy state (mirrors the driver's fc_* fields).
 * enable_mode / attach_polls are inputs only, not stored here.
 */
typedef struct {
    int32_t hv_stage;
    int32_t hv_wait_polls;
    int32_t pd_req_mv;
    int32_t qc_req_mv;
    int32_t applied_icl_ua;
    int32_t target_icl_ua;
    int32_t applied_fcc_ua;
    int32_t target_fcc_ua;
    int32_t applied_fv_mv;
    int32_t collapse_ceiling_ua;
    int32_t we_suspended_chg;
    int32_t bypass_active;      /* full/100% charge tail (NOT charge-pump bypass) */
    int32_t fcc_init;
    int32_t thermal_suspended;
    int32_t hv_latched_off;
    int32_t hv_thermal_hold;    /* 43.0 C exit / 41.0 C re-arm */
    int32_t boost27_hold;       /* 38.0 C exit / 36.0 C re-arm (v2.5.0.0) */
    int32_t vbat_fault;
    int32_t s2_guard;
    int32_t qc_detect_sent;
    int32_t mode;
    int32_t sc8547_ready;
    int32_t charge_limit_active; /* v2.5.2.0: FCC=0 hardware bypass, USB input kept active */
    int32_t cl_legacy_fcc_held;  /* v2.5.2.0: legacy 5V branch forced FCC=0, restore on release */
    int32_t droop_clean_polls;   /* v2.6.3.0: consecutive stable-VBUS clean active-9V polls */
} QFCP_STATE;

/* Input snapshot for one policy step. */
typedef struct {
    int32_t enable_mode;        /* 0 = legacy 5V, 1 = 9V up to 27W/3A, 2 = 9V/2A cap */
    int32_t attach_polls;       /* FC evaluate count since attach */
    int32_t temp_x100;
    int32_t temp_valid;
    int32_t volt_uv;
    int32_t volt_valid;
    int32_t curr_ua;
    int32_t curr_valid;
    int32_t batt_status;
    int32_t batt_status_valid;
    int32_t soc_x100;
    int32_t soc_valid;
    int32_t vbus_uv;
    int32_t vbus_valid;
    int32_t usb_curr_max_ua;
    int32_t usb_curr_max_valid;
    int32_t usb_limit_ua;
    int32_t usb_limit_valid;
    int32_t usb_adap_type;
    int32_t usb_adap_valid;
    int32_t usb_subtype;
    int32_t usb_subtype_valid;
    int32_t vbus_collapse;
    int32_t vbus_collapse_valid;
    uint32_t power_max_w;       /* rounded max charger power, e.g. PowerMaxW */
    int32_t charger_enabled;
    int32_t charger_enabled_valid;
    /* v2.5.2.0 charge-limit registry inputs (polled dynamically, zero reboot) */
    int32_t charge_limit_enable;     /* 0 = off (default), 1 = on */
    int32_t charge_limit_percent;    /* default 80, clamped 60..95 */
    int32_t charge_limit_bypass_once;/* 1 = one-time override to charge to 100% */
} QFCP_INPUT;

/* Output decision for one policy step. -1 = no SET request. */
typedef struct {
    int32_t set_pd_mv;          /* -1 none; 0 / 5000 / 9000 only */
    int32_t set_qc_mv;          /* -1 none; 0 / 5000 / 9000 only */
    int32_t set_fv_mv;          /* -1 none; mV */
    int32_t set_icl_ua;         /* -1 none; uA */
    int32_t set_fcc_ua;         /* -1 none; uA */
    int32_t set_charger_en;     /* -1 none; 0 / 1 */
    int32_t hv_up;
    int32_t hv_down;
    int32_t collapse_flag;
    int32_t thermal_changed;
    int32_t vbat_fault_new;
    int32_t s2_guard_new;
    int32_t sc8547_fail;
    int32_t boost27_enter;
    int32_t boost27_leave;
    int32_t boost27_active;
    int32_t suspend_charger;
    int32_t mode;
    int32_t fast_poll_ms;       /* 0 = none; max window requested */
    int32_t charge_limit_active;  /* v2.5.2.0 live mirror of st->charge_limit_active */
    int32_t charge_limit_changed; /* v2.5.2.0: 1 on enter/exit edge */
} QFCP_OUT;

/* SC8547A dual-side verify callback; NULL treats st->sc8547_ready as result. */
typedef int (*QFCP_SC8547_APPLY_FN)(void *ctx);

static inline uint32_t qfcp_umin(uint32_t a, uint32_t b) {
    return (a < b) ? a : b;
}

static inline void qfcp_fast(QFCP_OUT *out, int32_t ms) {
    if (ms > out->fast_poll_ms) out->fast_poll_ms = ms;
}

static inline void qfcp_out_reset(QFCP_OUT *out) {
    out->set_pd_mv = -1;
    out->set_qc_mv = -1;
    out->set_fv_mv = -1;
    out->set_icl_ua = -1;
    out->set_fcc_ua = -1;
    out->set_charger_en = -1;
    out->hv_up = 0;
    out->hv_down = 0;
    out->collapse_flag = 0;
    out->thermal_changed = 0;
    out->vbat_fault_new = 0;
    out->s2_guard_new = 0;
    out->sc8547_fail = 0;
    out->boost27_enter = 0;
    out->boost27_leave = 0;
    out->boost27_active = 0;
    out->suspend_charger = 0;
    out->mode = FC_MODE_IDLE_5V;
    out->fast_poll_ms = 0;
    out->charge_limit_active = 0;
    out->charge_limit_changed = 0;
}

/* v2.5.2.0: clamp ChargeLimitPercent to 60..95 (caller defaults missing to 80). */
static inline int32_t qfcp_clamp_charge_limit_pct(int32_t pct) {
    if (pct < QFCP_CHARGE_LIMIT_MIN_PCT) return QFCP_CHARGE_LIMIT_MIN_PCT;
    if (pct > QFCP_CHARGE_LIMIT_MAX_PCT) return QFCP_CHARGE_LIMIT_MAX_PCT;
    return pct;
}

/* v2.6.0.0 pure policy helper: desired Win11 Smart Charging Heart flag
 * (isChargeLimitState). 1 when protection is enabled and no one-time 100%
 * override is pending; 0 otherwise.
 * v2.6.1.0: battc.sys publish temporarily removed after the 0x11D crash.
 * v2.6.2.0: re-enabled — 0x11D was proven to be a torn SYSTEM hive from GPU
 * hot-restart, NOT QcomPower/BatteryClassUpdateData (verified live status=0). */
static inline uint32_t qfcp_smart_charge_flag(int32_t charge_limit_enable, int32_t charge_limit_bypass_once) {
    return (charge_limit_enable != 0 && charge_limit_bypass_once == 0) ? 1U : 0U;
}

/* v2.6.3.0: should the Win11 Smart Charging indicator be pushed to battc.sys?
 *   want          = desired ChargeLimitState flag (qfcp_smart_charge_flag)
 *   last_reported = last successfully reported flag, or < 0 when never reported
 *   force         = 1 on D0 resume (S0ix wake) or USB plug/unplug transition
 * Push on first report or any desired-state change; a forced event additionally
 * re-asserts alignment when protection is armed (want == 1) so the taskbar plug
 * icon / "智能充电" status survives Modern Standby and USB-C replug. Failures
 * keep last_reported stale so the next PASSIVE worker pass retries naturally. */
static inline int32_t qfcp_smart_charge_should_push(int32_t want, int32_t last_reported, int32_t force) {
    int32_t w = (want != 0) ? 1 : 0;
    if (last_reported < 0) return 1;
    if (w != last_reported) return 1;
    if (force && w != 0) return 1;
    return 0;
}

/* v2.6.3.0: USB plug/unplug transition detector (snapshot UsbOnline edge). */
static inline int32_t qfcp_smart_charge_usb_edge(int32_t prev_online, int32_t new_online) {
    return (((prev_online != 0) != (new_online != 0)) ? 1 : 0);
}

/* v2.6.3.0: IRP_MN_SET_POWER (0x02) resume detector.
 * POWER_STATE_TYPE: SystemPowerState=0 / DevicePowerState=1.
 * POWER_SYSTEM_STATE Working=1 / PowerDeviceD0=1. */
static inline int32_t qfcp_is_power_resume(int32_t minor, int32_t state_type, int32_t state) {
    if (minor != 0x02) return 0;
    if (state != 1) return 0;
    return (state_type == 0 || state_type == 1) ? 1 : 0;
}

/*
 * v2.5.2.0 battery health charge-limit state machine (3% hysteresis).
 *   - Enable == 1 && BypassOnce == 0:
 *       enter  when soc_valid && soc_x100 >= limitPct * 100
 *       remain latched until soc_valid && soc_x100 <= (limitPct - 3) * 100
 *       (invalid SOC never enters and never releases an active latch)
 *   - Enable == 0 || BypassOnce == 1: clear immediately.
 * Only updates the latch + OUT mirrors; FCC=0 is applied by the caller so the
 * USB input path (PD/QC voltage + ICL + CHARGER_EN) stays completely normal.
 */
static inline void qfcp_update_charge_limit(QFCP_STATE *st, const QFCP_INPUT *in, QFCP_OUT *out) {
    int32_t prev = (st->charge_limit_active != 0) ? 1 : 0;
    if (in->charge_limit_enable != 0 && in->charge_limit_bypass_once == 0) {
        int32_t limitPct = qfcp_clamp_charge_limit_pct(in->charge_limit_percent);
        int32_t rearmPct = limitPct - QFCP_CHARGE_LIMIT_HYST_PCT;
        if (!st->charge_limit_active) {
            if (in->soc_valid && in->soc_x100 >= limitPct * 100) {
                st->charge_limit_active = 1;
            }
        } else if (in->soc_valid && in->soc_x100 <= rearmPct * 100) {
            st->charge_limit_active = 0;
        }
    } else {
        st->charge_limit_active = 0;
    }
    st->charge_limit_active = (st->charge_limit_active != 0) ? 1 : 0;
    out->charge_limit_active = st->charge_limit_active;
    if (st->charge_limit_active != prev) out->charge_limit_changed = 1;
}

/*
 * v2.5.2.0 one-time override auto-reset on USB unplug (Attached -> Detached).
 * Clears the active bypass latch and the BypassOnce mirror. Returns 1 when the
 * mirror held 1 and the caller must write ChargeLimitBypassOnce=0 to Parameters.
 */
static inline int32_t qfcp_charge_limit_on_unplug(int32_t *active, int32_t *bypass_once) {
    int32_t need_write = (bypass_once && *bypass_once != 0) ? 1 : 0;
    if (bypass_once) *bypass_once = 0;
    if (active) *active = 0;
    return need_write;
}

/*
 * 1S Vbat taper cap for 9 V >2 A boost, in mA.
 * Below 4300 mV: full 3000 mA. 4300..4449 mV: monotonic taper from 2900 mA
 * down to ~2000 mA (strictly below 3000 mA once Vbat reaches 4300 mV).
 * At >= 4450 mV the HV gate drops 9 V to 5 V before this cap is used.
 */
static inline uint32_t qfcp_vbat_max_icl_ma(uint32_t vbat_mv) {
    if (vbat_mv < QFCP_VBAT_BOOST_MAX_MV) return 3000U;
    if (vbat_mv >= QFCP_VBAT_TAPER_END_MV) return 2000U;
    return 2000U + ((QFCP_VBAT_TAPER_END_MV - vbat_mv) * 900U) / 150U;
}

/*
 * 1S Vbat taper cap for battery charge current (FCC), in mA.
 * Below 4300 mV: full 4000 mA. 4300..4449 mV: monotonic linear taper from
 * 4000 mA down to 1500 mA. At >= 4450 mV: 1500 mA CV tail (float is 4455 mV).
 */
static inline uint32_t qfcp_vbat_max_fcc_ma(uint32_t vbat_mv) {
    if (vbat_mv < (uint32_t)QFCP_FCC_TAPER_START_MV) return 4000U;
    if (vbat_mv >= QFCP_VBAT_TAPER_END_MV) return 1500U;
    return 1500U + ((QFCP_VBAT_TAPER_END_MV - vbat_mv) * 2500U) / 150U;
}

/* Rounded charger max power in watts (same math as publish_battery telemetry). */
static inline uint32_t qfcp_calc_power_max_w(
    int32_t usb_uv, int32_t usb_uv_valid,
    int32_t usb_volt_max_uv, int32_t usb_volt_max_valid,
    int32_t usb_curr_ua, int32_t usb_curr_valid,
    int32_t usb_curr_max_ua, int32_t usb_curr_max_valid,
    int32_t usb_input_limit_ua, int32_t usb_input_limit_valid)
{
    uint32_t now_mv = 0U, vmax_mv = 0U, cur_ma = 0U, imax_ma = 0U, lim_ma = 0U;
    uint64_t w;
    if (usb_uv_valid && usb_uv >= 2500000 && usb_uv <= 30000000) {
        now_mv = (uint32_t)usb_uv / 1000U;
    }
    if (usb_volt_max_valid && usb_volt_max_uv >= 2500000 && usb_volt_max_uv <= 30000000) {
        vmax_mv = (uint32_t)usb_volt_max_uv / 1000U;
    }
    if (vmax_mv == 0U) vmax_mv = now_mv;
    if (now_mv > vmax_mv) vmax_mv = now_mv;
    if (usb_curr_max_valid && usb_curr_max_ua > 0 && usb_curr_max_ua <= 30000000) {
        imax_ma = (uint32_t)usb_curr_max_ua / 1000U;
    }
    if (usb_input_limit_valid && usb_input_limit_ua > 0 && usb_input_limit_ua <= 30000000) {
        lim_ma = (uint32_t)usb_input_limit_ua / 1000U;
    }
    if (lim_ma > imax_ma) imax_ma = lim_ma;
    if (usb_curr_valid && usb_curr_ua > 0 && usb_curr_ua <= 30000000) {
        cur_ma = (uint32_t)usb_curr_ua / 1000U;
    }
    if (cur_ma > imax_ma) imax_ma = cur_ma;
    if (vmax_mv == 0U || imax_ma == 0U) return 0U;
    w = ((uint64_t)vmax_mv * (uint64_t)imax_ma + 500000ULL) / 1000000ULL;
    if (w > 300ULL) w = 300ULL;
    return (uint32_t)w;
}

/*
 * Defense-in-depth clamp applied at enqueue time (fc_enqueue_usb_set).
 * Limits ICL to 500..3000 mA; >2000 mA only for PD 9 V with mode==1,
 * Sc8547Ready==1, no QC HV, and never above the latched collapse ceiling.
 */
static inline int32_t qfcp_clamp_icl_enqueue_ua(int32_t val_ua, int32_t pd_req_mv, int32_t qc_req_mv,
                                                int32_t sc8547_ready, int32_t enable_mode,
                                                int32_t ceiling_ua)
{
    int32_t hi = (int32_t)QFCP_MAX_ICL_UA;
    if (pd_req_mv > QFCP_5V_MV || qc_req_mv > QFCP_5V_MV) {
        if (pd_req_mv != QFCP_9V_MV && qc_req_mv != QFCP_9V_MV) hi = (int32_t)QFCP_LEGACY_ICL_UA;
        if (qc_req_mv > QFCP_5V_MV) hi = (int32_t)QFCP_LEGACY_ICL_UA; /* 27 W is PD-9V only */
        if (sc8547_ready == 0) hi = (int32_t)QFCP_LEGACY_ICL_UA;
        if (enable_mode != 1) hi = (int32_t)QFCP_LEGACY_ICL_UA;
    }
    if (val_ua > hi) val_ua = hi;
    if (ceiling_ua > 0 && val_ua > ceiling_ua) val_ua = ceiling_ua;
    if (val_ua < (int32_t)QFCP_MIN_ICL_UA) val_ua = (int32_t)QFCP_MIN_ICL_UA;
    return val_ua;
}

static inline void qfcp_set_pd(QFCP_STATE *st, QFCP_OUT *out, int32_t mv) {
    out->set_pd_mv = mv;
    st->pd_req_mv = mv;
}

static inline void qfcp_set_qc(QFCP_STATE *st, QFCP_OUT *out, int32_t mv) {
    out->set_qc_mv = mv;
    st->qc_req_mv = mv;
}

/*
 * One deterministic safety policy step. Updates *st as if all emitted SETs are
 * accepted; the kernel wrapper snapshots *st and rolls back request fields if
 * the non-blocking GLink SET queue rejects a command.
 */
static inline int qfcp_step(QFCP_STATE *st, const QFCP_INPUT *in, QFCP_OUT *out,
                            QFCP_SC8547_APPLY_FN apply_fn, void *apply_ctx)
{
    int32_t prev_target_icl = st->target_icl_ua;

    qfcp_out_reset(out);

    /* ---- v2.5.2.0 battery health charge limit / PM8550B bypass latch ---------
     * Evaluated in every mode (including legacy 5V) and BEFORE thermal suspend,
     * but only gates battery charge current (FCC=0); thermal suspend below still
     * early-returns first and overrides everything with CHARGER_EN=0/ICL=500mA. */
    qfcp_update_charge_limit(st, in, out);

    /* ---- 0. EnableFastCharge == 0: legacy 5 V behavior, drop any active HV ---- */
    if (in->enable_mode <= 0) {
        if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
        if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
        if (st->we_suspended_chg) {
            if (in->charger_enabled_valid && in->charger_enabled != 0) {
                st->we_suspended_chg = 0;
            } else {
                out->set_charger_en = 1;
                st->we_suspended_chg = 0;
            }
        }
        st->hv_stage = FC_HV_IDLE;
        st->hv_wait_polls = 0;
        st->mode = FC_MODE_IDLE_5V;
        st->target_icl_ua = 0;
        st->target_fcc_ua = 0;
        if (st->charge_limit_active) {
            /* Legacy 5V + 80% health limit: USB input untouched, only FCC=0. */
            st->cl_legacy_fcc_held = 1;
            if (st->applied_fcc_ua != 0 || !st->fcc_init) {
                out->set_fcc_ua = 0;
                st->applied_fcc_ua = 0;
                st->fcc_init = 1;
            }
        } else if (st->cl_legacy_fcc_held) {
            /* Limit released in legacy 5V: restore normal FCC ceiling (<=4 A). */
            out->set_fcc_ua = (int32_t)QFCP_MAX_FCC_UA;
            st->applied_fcc_ua = (int32_t)QFCP_MAX_FCC_UA;
            st->fcc_init = 1;
            st->cl_legacy_fcc_held = 0;
        }
        if (prev_target_icl > (int32_t)QFCP_BOOST_THRESHOLD_UA) out->boost27_leave = 1;
        out->mode = st->mode;
        return 0;
    }

    /* ---- 1. Thermal guard & CHARGER_EN suspend --------------------------------
     * <0 C or invalid or >=53 C: suspend charging (CHARGER_EN=0, ICL 500 mA, FCC 0).
     * While suspended, resume only when 2.0 C <= Tbat <= 40.0 C (hysteresis).
     * 10.0 C <= Tbat < 43.0 C is the HV band; 5.0 C <= Tbat < 45.0 C allows 5 V 2 A. */
    int32_t temp = in->temp_x100;
    int tempOk = (in->temp_valid && temp >= QFCP_TEMP_INVALID_LO_C &&
                  temp <= QFCP_TEMP_INVALID_HI_C) ? 1 : 0;
    int suspendNow = (!tempOk || temp < QFCP_TEMP_SUSPEND_LO_C ||
                      temp >= QFCP_TEMP_SUSPEND_HI_C) ? 1 : 0;
    if (st->thermal_suspended) {
        suspendNow = !(tempOk && temp >= QFCP_TEMP_RESUME_MIN_C &&
                       temp <= QFCP_TEMP_RESUME_MAX_C);
    }
    if (suspendNow) {
        if (!st->thermal_suspended) {
            st->thermal_suspended = 1;
            out->thermal_changed = 1;
            qfcp_fast(out, 3000);
        }
        if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
        if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
        if (st->applied_icl_ua != (int32_t)QFCP_MIN_ICL_UA) {
            out->set_icl_ua = (int32_t)QFCP_MIN_ICL_UA;
            st->applied_icl_ua = (int32_t)QFCP_MIN_ICL_UA;
        }
        st->target_icl_ua = (int32_t)QFCP_MIN_ICL_UA;
        st->target_fcc_ua = 0;
        if (st->applied_fcc_ua != 0 || !st->fcc_init) {
            out->set_fcc_ua = 0;
            st->applied_fcc_ua = 0;
            st->fcc_init = 1;
        }
        if (!in->charger_enabled_valid || in->charger_enabled != 0) {
            out->set_charger_en = 0;
            st->we_suspended_chg = 1;
        }
        st->hv_stage = FC_HV_IDLE;
        st->hv_wait_polls = 0;
        st->mode = FC_MODE_IDLE_5V;
        if (prev_target_icl > (int32_t)QFCP_BOOST_THRESHOLD_UA) out->boost27_leave = 1;
        out->suspend_charger = 1;
        out->mode = st->mode;
        return 0;
    } else if (st->thermal_suspended) {
        st->thermal_suspended = 0;
        out->thermal_changed = 1;
        qfcp_fast(out, 3000);
    }
    if (st->we_suspended_chg) {
        if (in->charger_enabled_valid && in->charger_enabled != 0) {
            st->we_suspended_chg = 0;
        } else {
            out->set_charger_en = 1;
            st->we_suspended_chg = 0;
        }
    }

    /* ---- 2. Single-cell (1S) / 2S VBAT safety checks --------------------------- */
    int vbattOk = (in->volt_valid && in->volt_uv >= QFCP_VBAT_MIN_UV &&
                   in->volt_uv <= QFCP_VBAT_MAX_UV) ? 1 : 0;
    uint32_t vbattUv = vbattOk ? (uint32_t)in->volt_uv : 0U;
    if (vbattOk && vbattUv >= (uint32_t)(QFCP_VBAT_2S_GUARD_MV * 1000)) {
        if (!st->s2_guard) {
            st->s2_guard = 1;
            out->s2_guard_new = 1;
        }
        st->hv_latched_off = 1;
    } else if (vbattOk && vbattUv >= (uint32_t)(QFCP_VBAT_FAULT_MV * 1000)) {
        if (!st->vbat_fault) {
            st->vbat_fault = 1;
            out->vbat_fault_new = 1;
        }
        st->hv_latched_off = 1;
    }
    if (st->s2_guard) {
        /* 2S guard: abort HV and leave 1S policy writes disabled. */
        if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
        if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
        st->hv_stage = FC_HV_IDLE;
        st->hv_wait_polls = 0;
        st->mode = FC_MODE_IDLE_5V;
        st->target_icl_ua = 0;
        st->target_fcc_ua = 0;
        out->boost27_active = 0;
        if (prev_target_icl > (int32_t)QFCP_BOOST_THRESHOLD_UA) out->boost27_leave = 1;
        out->mode = st->mode;
        return 0;
    }

    /* ---- 3. Adapter classification & thermal bands ----------------------------- */
    uint32_t adap = in->usb_adap_valid ? (uint32_t)in->usb_adap_type : 0U;
    uint32_t sub = in->usb_subtype_valid ? (uint32_t)in->usb_subtype : 0U;
    int isPd = (adap == 6U || adap == 7U || adap == 8U || adap == 17U) ? 1 : 0;
    int isQc = (!isPd && sub == 4U) ? 1 : 0;
    int isDcp = (!isPd && !isQc && (adap == 2U || adap == 9U)) ? 1 : 0;
    int isTypeC = (!isPd && !isQc && !isDcp && adap == 5U) ? 1 : 0;
    int isCdp = (!isPd && !isQc && !isDcp && adap == 3U) ? 1 : 0;

    if (tempOk && temp >= QFCP_TEMP_HV_EXIT_C) st->hv_thermal_hold = 1;
    else if (tempOk && temp <= QFCP_TEMP_HV_REARM_C) st->hv_thermal_hold = 0;
    /* 27 W thermal hysteresis: exit >=38.0 C, re-enter only <=36.0 C. */
    if (tempOk && temp >= QFCP_TEMP_BOOST_EXIT_C) st->boost27_hold = 1;
    else if (tempOk && temp <= QFCP_TEMP_BOOST_REARM_C) st->boost27_hold = 0;

    int normalBand = (!st->thermal_suspended && tempOk &&
                      temp >= QFCP_TEMP_HV_LO_C && temp < QFCP_TEMP_HV_EXIT_C) ? 1 : 0;
    int safe5vBand = (!st->thermal_suspended && tempOk &&
                      temp >= QFCP_TEMP_COLD_C && temp < QFCP_TEMP_5V_MAX_C) ? 1 : 0;
    int coldBand = (!st->thermal_suspended && tempOk && temp < QFCP_TEMP_COLD_C) ? 1 : 0;
    int warmBand = (!st->thermal_suspended && tempOk && temp >= QFCP_TEMP_5V_MAX_C) ? 1 : 0;

    uint32_t vbusUv = in->vbus_valid ? (uint32_t)in->vbus_uv : 0U;
    /* vbus_ov_thr_mv = 10200 mV: hard OVP latch; never request > 9000 mV anyway. */
    int vbusOverVolt = (in->vbus_valid && vbusUv > (uint32_t)(QFCP_VBUS_OV_THR_MV * 1000)) ? 1 : 0;
    int32_t status = in->batt_status_valid ? in->batt_status : 0;
    int32_t ibattUa = in->curr_valid ? in->curr_ua : 0;
    int fullTail = (vbattOk && vbattUv >= (uint32_t)(QFCP_VBAT_FULL_TAIL_MV * 1000) &&
                    (status == 4 || ibattUa > -500000)) ? 1 : 0;
    /* Full-charge tail latch (inhibits FCC only while the 1S pack is genuinely
     * full). v2.5.1.0 fix: v2.5.0.0 cleared it only when SOC < 95% AND Vbat <
     * 4300 mV, which deadlocked a pack resting at 95..99% SOC with Vbat=4266 mV
     * and FCC stuck at 0 (live TargetFccMa=0 / AppliedFccMa=0). Now clears as
     * soon as Vbat < 4300 mV or SOC < 98% (or Vbat invalid). */
    if (vbattOk && vbattUv >= (uint32_t)(QFCP_VBAT_BOOST_MAX_MV * 1000) &&
        (status == 4 || (in->soc_valid && in->soc_x100 >= 10000 &&
                         vbattUv >= (uint32_t)(QFCP_VBAT_FULL_TAIL_MV * 1000)))) {
        st->bypass_active = 1;
    } else if (!vbattOk ||
               vbattUv < (uint32_t)(QFCP_VBAT_BOOST_MAX_MV * 1000) ||
               (in->soc_valid && in->soc_x100 < 9800)) {
        st->bypass_active = 0;
    }
    if (vbusOverVolt) st->hv_latched_off = 1;

    /* 9V HV gate: normal thermal band only, Vbat < 4450 mV, no fault/2S/full/Ov latch,
     * and BOTH Master+Slave SC8547A initialized & read back cleanly (Sc8547Ready == 1). */
    int allowHv = (normalBand && !st->hv_thermal_hold && vbattOk &&
                   vbattUv < (uint32_t)(QFCP_VBAT_TAPER_END_MV * 1000) &&
                   !st->vbat_fault && !st->s2_guard && !st->hv_latched_off &&
                   !fullTail && !st->bypass_active && !vbusOverVolt &&
                   st->sc8547_ready != 0) ? 1 : 0;
    int hvHigh = (in->vbus_valid && vbusUv >= (uint32_t)(QFCP_VBUS_9V_MIN_MV * 1000) &&
                  vbusUv <= (uint32_t)(QFCP_VBUS_OV_THR_MV * 1000)) ? 1 : 0;

    /* ---- 4. PD/QC 9V HV sequence (DROP ICL -> request 9V -> verify VBUS) ------- */
    if (isPd || isQc) {
        if (!allowHv) {
            if (st->pd_req_mv > QFCP_5V_MV) {
                qfcp_set_pd(st, out, QFCP_5V_MV);
                out->hv_down = 1;
            }
            if (st->qc_req_mv > QFCP_5V_MV) {
                qfcp_set_qc(st, out, QFCP_5V_MV);
                out->hv_down = 1;
            }
            if (st->hv_stage == FC_HV_DROP_ICL || st->hv_stage == FC_HV_WAIT_9V ||
                st->hv_stage == FC_HV_ACTIVE_9V) {
                st->hv_stage = st->hv_latched_off ? FC_HV_FALLBACK_5V : FC_HV_IDLE;
            }
            st->hv_wait_polls = 0;
        } else if (hvHigh) {
            if (st->hv_stage != FC_HV_ACTIVE_9V) {
                st->hv_stage = FC_HV_ACTIVE_9V;
                out->hv_up = 1;
            }
            st->hv_wait_polls = 0;
        } else if (st->hv_stage == FC_HV_IDLE) {
            /* Verify both Master+Slave SC8547A PDQC regs (0x2B = 0x00) right before 9V. */
            int applyOk;
            if (apply_fn) {
                applyOk = apply_fn(apply_ctx) ? 1 : 0;
            } else {
                applyOk = (st->sc8547_ready != 0) ? 1 : 0;
            }
            if (!applyOk) {
                st->sc8547_ready = 0;
                st->hv_stage = FC_HV_FALLBACK_5V;
                out->sc8547_fail = 1;
            } else {
                st->sc8547_ready = 1;
                out->set_icl_ua = (int32_t)QFCP_MIN_ICL_UA;
                st->applied_icl_ua = (int32_t)QFCP_MIN_ICL_UA;
                st->hv_stage = FC_HV_DROP_ICL;
                st->hv_wait_polls = 0;
                qfcp_fast(out, 2000);
            }
        } else if (st->hv_stage == FC_HV_DROP_ICL) {
            st->hv_wait_polls++;
            int iclDropped = (in->usb_limit_valid && in->usb_limit_ua > 0 &&
                              in->usb_limit_ua <= 600000) ? 1 : 0;
            if (st->hv_wait_polls >= 6 && !iclDropped) {
                /* ICL 500 mA drop never confirmed by ADSP readback: NEVER request 9V. */
                if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
                if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
                st->hv_stage = FC_HV_FALLBACK_5V;
                st->hv_latched_off = 1;
                st->hv_wait_polls = 0;
                out->hv_down = 1;
            } else if (iclDropped) {
                /* HARD CAP: only 9000 mV can ever be requested here. */
                if (isPd) qfcp_set_pd(st, out, QFCP_9V_MV);
                else qfcp_set_qc(st, out, QFCP_9V_MV);
                st->hv_stage = FC_HV_WAIT_9V;
                st->hv_wait_polls = 0;
                out->hv_up = 1;
                qfcp_fast(out, 2000);
            } else {
                /* Wait for the fast USB_PROP_INPUT_LIMIT readback to confirm <=500-600 mA. */
                qfcp_fast(out, 2000);
            }
        } else if (st->hv_stage == FC_HV_WAIT_9V) {
            st->hv_wait_polls++;
            if (st->hv_wait_polls < QFCP_HV_WAIT_POLLS) {
                qfcp_fast(out, 2000);
            } else if (hvHigh) {
                st->hv_stage = FC_HV_ACTIVE_9V;
                st->hv_wait_polls = 0;
                qfcp_fast(out, 2000);
            } else {
                /* 9V not reached: fall back to 5V and never boost again this session. */
                if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
                if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
                st->hv_stage = FC_HV_FALLBACK_5V;
                st->hv_latched_off = 1;
                st->hv_wait_polls = 0;
                out->hv_down = 1;
                qfcp_fast(out, 2000);
            }
        } else if (st->hv_stage == FC_HV_FALLBACK_5V) {
            if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
            if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
        }
    } else {
        /* Non-PD/QC adapter: ensure any prior HV request is dropped back to 5V. */
        if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
        if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
        if (st->hv_stage == FC_HV_DROP_ICL || st->hv_stage == FC_HV_WAIT_9V ||
            st->hv_stage == FC_HV_ACTIVE_9V) {
            st->hv_stage = FC_HV_IDLE;
            st->hv_wait_polls = 0;
        }
        /* DCP QC detect only when Sc8547Ready == 1 & HV allowed (never when Sc8547Ready == 0). */
        if (isDcp && allowHv && !st->qc_detect_sent && in->attach_polls >= 2) {
            qfcp_set_qc(st, out, 0);
            st->qc_detect_sent = 1;
            qfcp_fast(out, 2000);
        }
    }

    /* During DROP_ICL / WAIT_9V keep ICL at 500 mA and defer ICL/FCC ramp. */
    if (isPd || isQc) {
        if (st->hv_stage == FC_HV_DROP_ICL || st->hv_stage == FC_HV_WAIT_9V) {
            int32_t fvMv = QFCP_FV_NORMAL_MV;
            if (coldBand) fvMv = QFCP_FV_COLD_MV;
            else if (warmBand) fvMv = QFCP_FV_WARM_MV;
            if (fvMv > QFCP_FV_NORMAL_MV) fvMv = QFCP_FV_NORMAL_MV;
            if (st->applied_fv_mv != fvMv) {
                out->set_fv_mv = fvMv;
                st->applied_fv_mv = fvMv;
            }
            st->mode = FC_MODE_IDLE_5V;
            st->target_icl_ua = (int32_t)QFCP_MIN_ICL_UA;
            if (st->charge_limit_active) {
                /* v2.5.2.0: battery health limit holds hardware FCC=0 even while
                 * 9V negotiation keeps ICL pinned at 500 mA. */
                st->target_fcc_ua = 0;
                if (st->applied_fcc_ua != 0 || !st->fcc_init) {
                    out->set_fcc_ua = 0;
                    st->applied_fcc_ua = 0;
                    st->fcc_init = 1;
                }
            } else {
                /* Keep a non-zero FCC target reported while negotiating; hardware FCC
                 * is left untouched (out->set_fcc_ua == -1) and 500 mA ICL bounds draw. */
                if (st->target_fcc_ua <= 0) st->target_fcc_ua = (int32_t)QFCP_LEGACY_ICL_UA;
            }
            out->mode = st->mode;
            return 0;
        }
    }

    /* ---- 5. VBUS droop / brownout guard (v2.5.1.0 two-tier active-9V UV) --------
     * Real-silicon USB-C cable IR drop makes VBUS at the PMIC pin droop ~0.6-1.0 V
     * at 2..3 A (captured: 8424 mV @ 1.87 A -> ~7900-8100 mV @ 2.6 A). v2.5.0.0
     * treated every active-9V reading < 8200 mV as a brownout and permanently
     * latched HV off. Two clean safety tiers instead:
     *
     *   Tier 1 - mild cable droop (7500 <= VBUS < 8000 mV while ACTIVE_9V, or a
     *            VBUS_COLLAPSE flag while applied ICL > 1500 mA):
     *            AICL-style step ICL down 250 mA (floor 1500 mA), latch
     *            collapse_ceiling_ua, STAY AT 9 V (no 5 V fallback, no
     *            hv_latched_off).
     *   Tier 2 - true 9 V brownout (VBUS < 7400 mV while ACTIVE_9V, or
     *            VBUS_COLLAPSE once already at the <= 1500 mA droop floor):
     *            step ICL down, drop cleanly to 5 V and latch hv_latched_off = 1
     *            for this plug session.
     *   At 5 V (non-HV stage): VBUS_COLLAPSE or VBUS < 4450 mV steps ICL down
     *   500 mA and latches the session ceiling (never latches HV off directly).
     */
    int hvActiveStage = ((isPd || isQc) && st->hv_stage == FC_HV_ACTIVE_9V) ? 1 : 0;
    int vbusCollapseFlag = (in->vbus_collapse_valid && in->vbus_collapse != 0) ? 1 : 0;
    int collapse = 0;
    int collapsedHv = 0;
    int mildDroop = 0;
    if (hvActiveStage) {
        if (in->attach_polls >= 2 && in->vbus_valid &&
            vbusUv < (uint32_t)(QFCP_VBUS_BROWNOUT_MV * 1000)) {
            collapse = 1;
            collapsedHv = 1;            /* true 9V brownout -> drop to 5V */
        } else if (vbusCollapseFlag) {
            collapse = 1;
            if (st->applied_icl_ua > (int32_t)QFCP_ICL_DROOP_FLOOR_UA) {
                mildDroop = 1;          /* AICL down-step, stay at 9V */
            } else {
                collapsedHv = 1;        /* collapse at the 1500 mA floor -> brownout */
            }
        } else if (in->attach_polls >= 2 && in->vbus_valid &&
                   vbusUv < (uint32_t)(QFCP_VBUS_DROOP_HI_MV * 1000)) {
            collapse = 1;
            mildDroop = 1;              /* cable IR droop: AICL down-step, stay at 9V */
        }
    } else if (vbusCollapseFlag) {
        collapse = 1;
    } else if (in->attach_polls >= 2 && in->vbus_valid && vbusUv < 4450000U) {
        collapse = 1;
    }
    if (collapse) {
        uint32_t cur = (st->applied_icl_ua > 0) ? (uint32_t)st->applied_icl_ua : QFCP_MIN_ICL_UA;
        uint32_t reduced;
        if (mildDroop) {
            /* Tier 1: 250 mA AICL step-down, floored at 1500 mA, stay at 9V. */
            reduced = (cur > (uint32_t)QFCP_ICL_DROOP_STEP_UA)
                      ? (cur - (uint32_t)QFCP_ICL_DROOP_STEP_UA) : (uint32_t)QFCP_MIN_ICL_UA;
            if (reduced < (uint32_t)QFCP_ICL_DROOP_FLOOR_UA) reduced = (uint32_t)QFCP_ICL_DROOP_FLOOR_UA;
        } else {
            /* Tier 2 / 5V collapse: 500 mA step-down. */
            reduced = (cur > 750000U) ? (cur - (uint32_t)QFCP_ICL_STEP_UA) : (uint32_t)QFCP_MIN_ICL_UA;
            if (reduced < (uint32_t)QFCP_MIN_ICL_UA) reduced = (uint32_t)QFCP_MIN_ICL_UA;
        }
        if (in->enable_mode == 2 && reduced > (uint32_t)QFCP_LEGACY_ICL_UA) {
            reduced = (uint32_t)QFCP_LEGACY_ICL_UA; /* 18W cap holds on every path */
        }
        int ceilingChanged = 0;
        if (st->collapse_ceiling_ua == 0 || (int32_t)reduced < st->collapse_ceiling_ua) {
            st->collapse_ceiling_ua = (int32_t)reduced;
            ceilingChanged = 1;
        }
        if (st->applied_icl_ua != (int32_t)reduced) {
            out->set_icl_ua = (int32_t)reduced;
            st->applied_icl_ua = (int32_t)reduced;
        }
        if (collapsedHv) {
            /* True 9V brownout: drop back to 5V and latch HV off for this plug session. */
            if (st->pd_req_mv > QFCP_5V_MV) qfcp_set_pd(st, out, QFCP_5V_MV);
            if (st->qc_req_mv > QFCP_5V_MV) qfcp_set_qc(st, out, QFCP_5V_MV);
            st->hv_stage = FC_HV_FALLBACK_5V;
            st->hv_latched_off = 1;
            out->hv_down = 1;
        }
        if (ceilingChanged || collapsedHv) out->collapse_flag = 1;
        qfcp_fast(out, 1500);
    }

    /* ---- 5b. v2.6.3.0 high-power anti-lingering AICL recovery ----------------
     * A transient 9V cable droop latches collapse_ceiling_ua (down to the
     * 1500 mA droop floor). AICL step-down stays instant, but on 45W+ PD/PPS
     * adapters that stay at 9V with VBUS stable >= 8.1 V and zero collapse for
     * 12 consecutive polls, probe the latched ceiling back up by +250 mA.
     * Any new droop/collapse resets the streak and immediately re-latches. */
    {
        int hpStableClean = (hvActiveStage && !collapse && in->enable_mode == 1 && isPd &&
                             st->sc8547_ready != 0 && allowHv && normalBand &&
                             !st->boost27_hold && tempOk && temp < QFCP_TEMP_BOOST_EXIT_C &&
                             in->power_max_w >= QFCP_POWER_45W &&
                             in->vbus_valid &&
                             vbusUv >= (uint32_t)(QFCP_VBUS_STABLE_MV * 1000)) ? 1 : 0;
        if (!hpStableClean) {
            st->droop_clean_polls = 0;
        } else if (st->collapse_ceiling_ua > 0) {
            st->droop_clean_polls++;
            if (st->droop_clean_polls >= QFCP_HIGH_POWER_RECOVER_POLLS) {
                st->droop_clean_polls = 0;
                int32_t nextCeil = st->collapse_ceiling_ua + (int32_t)QFCP_RECOVER_STEP_UA;
                if (nextCeil >= (int32_t)QFCP_MAX_ICL_UA) {
                    st->collapse_ceiling_ua = 0; /* fully recovered to 27 W path */
                } else {
                    st->collapse_ceiling_ua = nextCeil;
                }
            }
        } else {
            st->droop_clean_polls = 0;
        }
    }

    /* ---- 6. Base targets & v2.5.1.0 25 W-class PD-9V boost gating -------------- */
    uint32_t usbMaxUa = (in->usb_curr_max_valid && in->usb_curr_max_ua > 0)
                        ? (uint32_t)in->usb_curr_max_ua : 0U;
    /* Active-9V includes the 7400..7800 mV cable-droop band while staying at 9V. */
    int hvActive = ((isPd || isQc) && st->hv_stage == FC_HV_ACTIVE_9V &&
                    in->vbus_valid &&
                    vbusUv >= (uint32_t)(QFCP_VBUS_BROWNOUT_MV * 1000) &&
                    vbusUv <= (uint32_t)(QFCP_VBUS_OV_THR_MV * 1000)) ? 1 : 0;
    uint32_t targetIcl = 500000U;
    uint32_t targetFcc = 1000000U;
    int boost27Cap = 0;

    if (hvActive) {
        /* v2.6.3.0: 45W+ PD/PPS stable high-power class (common safety gates;
         * thermal hold / mode==2 / non-PD are excluded here and keep their
         * existing derates below). */
        int highPower45 = (in->enable_mode == 1 && isPd && st->sc8547_ready != 0 &&
                           normalBand && !st->boost27_hold && tempOk &&
                           temp < QFCP_TEMP_BOOST_EXIT_C && allowHv &&
                           in->power_max_w >= QFCP_POWER_45W) ? 1 : 0;
        /* Phase-1.5 27 W gate: ALL conditions must hold simultaneously.
         * v2.5.1.0: real 25 W-class PD/PPS adapters report PowerMaxW == 25
         * (e.g. 5V*5A ADSP telemetry or 9V*2.77A rounded), which v2.5.0.0's
         * PowerMaxW >= 27 gate rejected. Gate is now PowerMaxW >= 22 OR
         * UsbCurrMax >= 2.5 A, and VBUS must be >= 8000 mV (the cable-droop edge). */
        int boost27Allowed = (in->enable_mode == 1 && st->sc8547_ready != 0 && isPd &&
                              hvActive && normalBand && !st->boost27_hold &&
                              tempOk && temp < QFCP_TEMP_BOOST_EXIT_C &&
                              allowHv && in->vbus_valid &&
                              vbusUv >= (uint32_t)(QFCP_VBUS_DROOP_HI_MV * 1000) &&
                              (in->power_max_w >= QFCP_POWER_BOOST_MIN_W ||
                               usbMaxUa >= (uint32_t)QFCP_USB_CURR_2500_UA) &&
                              st->collapse_ceiling_ua == 0 && !collapse) ? 1 : 0;
        if (boost27Allowed) {
            /* 9V target ICL = min(3000 mA, Vbat taper, charger cap); charger cap
             * respects UsbCurrMax when valid and >= 2 A, otherwise uses
             * (PowerMaxW * 1000) / 9 clamped 2000..3000 mA. */
            uint32_t taperMa = qfcp_vbat_max_icl_ma(vbattOk ? (vbattUv / 1000U) : 0U);
            uint32_t chargerCapMa;
            if (usbMaxUa >= (uint32_t)QFCP_USB_CURR_2000_UA) {
                chargerCapMa = usbMaxUa / 1000U;
                if (chargerCapMa > 3000U) chargerCapMa = 3000U;
            } else {
                chargerCapMa = (in->power_max_w * 1000U) / 9U;
                if (chargerCapMa < 2000U) chargerCapMa = 2000U;
                if (chargerCapMa > 3000U) chargerCapMa = 3000U;
            }
            uint32_t useMa = qfcp_umin(3000U, qfcp_umin(taperMa, chargerCapMa));
            if (useMa < 2000U) useMa = 2000U;
            targetIcl = useMa * 1000U;
            targetFcc = (uint32_t)QFCP_FCC_HV_UA;
            boost27Cap = 1;
        } else {
            /* 9V safe 18W mode (2A) or Thermal 38..43 C / mode==2 cap.
             * v2.5.1.0 AICL hold: if a mild cable droop latched a ceiling above
             * 2 A (mode 1 PD), hold that ceiling instead of collapsing to 2 A. */
            uint32_t nonBoostUa = (uint32_t)QFCP_LEGACY_ICL_UA;
            if (in->enable_mode == 1 && isPd && st->collapse_ceiling_ua > 0 &&
                (int32_t)st->collapse_ceiling_ua > (int32_t)QFCP_LEGACY_ICL_UA) {
                nonBoostUa = (uint32_t)st->collapse_ceiling_ua;
                if (nonBoostUa > (uint32_t)QFCP_MAX_ICL_UA) nonBoostUa = (uint32_t)QFCP_MAX_ICL_UA;
                uint32_t taperMa = qfcp_vbat_max_icl_ma(vbattOk ? (vbattUv / 1000U) : 0U);
                if (nonBoostUa > taperMa * 1000U) nonBoostUa = taperMa * 1000U;
                boost27Cap = 1;
            }
            if (isPd) {
                targetIcl = (usbMaxUa >= 500000U && usbMaxUa < nonBoostUa)
                            ? usbMaxUa : nonBoostUa;
                if (highPower45) {
                    /* v2.6.3.0: 45W+ PD/PPS at 9V: derive the safe ICL cap from
                     * PowerMaxW/9 (2000..3000 mA) so a stale low USB_CURR_MAX
                     * (e.g. 1500 mA) can never pin AppliedIclMa at 1500 mA when
                     * the droop ceiling / non-boost hold is active. Thermal hold
                     * and mode==2 are excluded from highPower45 above, so their
                     * 2000 mA derate still clamps nonBoostUa. */
                    uint32_t pCapMa = (in->power_max_w * 1000U) / 9U;
                    if (pCapMa < 2000U) pCapMa = 2000U;
                    if (pCapMa > 3000U) pCapMa = 3000U;
                    uint32_t hpUa = pCapMa * 1000U;
                    if (usbMaxUa >= (uint32_t)QFCP_USB_CURR_2000_UA && usbMaxUa < hpUa) {
                        hpUa = usbMaxUa;
                    }
                    targetIcl = qfcp_umin(hpUa, nonBoostUa);
                }
            } else {
                targetIcl = (uint32_t)QFCP_LEGACY_ICL_UA;
            }
            targetFcc = (uint32_t)QFCP_FCC_HV_UA;
        }
    } else if (isPd) {
        targetIcl = (usbMaxUa >= 500000U)
                    ? qfcp_umin(usbMaxUa, (uint32_t)QFCP_MAX_ICL_UA) : 1500000U;
        /* v2.5.1.0: 5 V high = 3000 mA FCC (was ICL+200 capped 3000). */
        targetFcc = (targetIcl >= (uint32_t)QFCP_LEGACY_ICL_UA)
                    ? (uint32_t)QFCP_FCC_5V_HIGH_UA : (targetIcl + 200000U);
    } else if (isQc) {
        targetIcl = (usbMaxUa >= 2500000U)
                    ? qfcp_umin(usbMaxUa, (uint32_t)QFCP_MAX_ICL_UA) : 2000000U;
        targetFcc = (targetIcl >= 2500000U) ? 3000000U : 2200000U;
    } else if (isDcp) {
        /* Even when Sc8547Ready==0: safely lift 5V ICL to 2000-3000mA for DCP without 9V. */
        targetIcl = (usbMaxUa >= 2500000U)
                    ? qfcp_umin(usbMaxUa, (uint32_t)QFCP_MAX_ICL_UA) : 2000000U;
        targetFcc = (targetIcl >= 2500000U) ? 3000000U : 2200000U;
    } else if (isTypeC) {
        targetIcl = (usbMaxUa >= 500000U)
                    ? qfcp_umin(usbMaxUa, (uint32_t)QFCP_MAX_ICL_UA) : 1500000U;
        targetFcc = (targetIcl >= (uint32_t)QFCP_LEGACY_ICL_UA)
                    ? (uint32_t)QFCP_FCC_5V_HIGH_UA : (targetIcl + 200000U);
    } else if (isCdp) {
        targetIcl = 1500000U;
        targetFcc = 1600000U;
    } else {
        targetIcl = (usbMaxUa >= 500000U && usbMaxUa <= 900000U) ? usbMaxUa : 500000U;
        targetFcc = 1000000U;
    }

    /* EnableFastCharge == 2 (18 W cap): 2000 mA ceiling on EVERY path. */
    if (in->enable_mode == 2 && targetIcl > (uint32_t)QFCP_LEGACY_ICL_UA) {
        targetIcl = (uint32_t)QFCP_LEGACY_ICL_UA;
    }

    /* Thermal derates */
    if (coldBand) {
        if (targetIcl > 1000000U) targetIcl = 1000000U;
        if (targetFcc > 1000000U) targetFcc = 1000000U;
    } else if (warmBand) {
        if (targetIcl > 1200000U) targetIcl = 1200000U;
        if (targetFcc > 1000000U) targetFcc = 1000000U;
    } else if (!normalBand && safe5vBand) {
        /* 5..10 C or 43..45 C shoulder bands: safe 5V 2A max, never 9V */
        if (targetIcl > 2000000U) targetIcl = 2000000U;
        if (targetFcc > 2000000U) targetFcc = 2000000U;
    }
    /* 1S Vbat FCC taper: 4000 mA < 4300 mV -> 1500 mA at >= 4450 mV. */
    if (targetFcc > 0U) {
        uint32_t fccTaperUa = qfcp_vbat_max_fcc_ma(vbattOk ? (vbattUv / 1000U) : 0U) * 1000U;
        if (targetFcc > fccTaperUa) targetFcc = fccTaperUa;
    }
    if (st->collapse_ceiling_ua > 0 && (int32_t)targetIcl > st->collapse_ceiling_ua) {
        targetIcl = (uint32_t)st->collapse_ceiling_ua;
    }
    if (st->bypass_active) targetFcc = 0;
    /* v2.5.2.0 battery health protection: while holding at limitPct, ONLY battery
     * charge current is cut (FCC=0). USB input voltage request (9V/5V), ICL
     * (2000..3000 mA) and CHARGER_EN remain completely untouched so the PM8550B
     * buck feeds VPH_PWR directly from the USB charger (hardware system bypass). */
    if (st->charge_limit_active) targetFcc = 0;
    if (targetIcl < 500000U) targetIcl = 500000U;
    if (targetIcl > (uint32_t)QFCP_MAX_ICL_UA) targetIcl = (uint32_t)QFCP_MAX_ICL_UA;
    {
        uint32_t hvCapUa = boost27Cap ? (uint32_t)QFCP_MAX_ICL_UA : (uint32_t)QFCP_LEGACY_ICL_UA;
        if (hvActive && targetIcl > hvCapUa) targetIcl = hvCapUa;
    }
    if (targetFcc > (uint32_t)QFCP_MAX_FCC_UA) targetFcc = (uint32_t)QFCP_MAX_FCC_UA;

    /* ---- 7. Apply FV first, then smooth ICL ramp (+500 mA steps), then FCC --- */
    int32_t fvMv = QFCP_FV_NORMAL_MV;
    if (coldBand) fvMv = QFCP_FV_COLD_MV;
    else if (warmBand) fvMv = QFCP_FV_WARM_MV;
    if (fvMv > QFCP_FV_NORMAL_MV) fvMv = QFCP_FV_NORMAL_MV;
    if (st->applied_fv_mv != fvMv) {
        out->set_fv_mv = fvMv;
        st->applied_fv_mv = fvMv;
    }

    uint32_t curIcl = (st->applied_icl_ua > 0) ? (uint32_t)st->applied_icl_ua : QFCP_MIN_ICL_UA;
    if (st->applied_icl_ua == 0 && in->usb_limit_valid && in->usb_limit_ua >= 500000) {
        curIcl = (uint32_t)in->usb_limit_ua;
        if (curIcl > (uint32_t)QFCP_MAX_ICL_UA) curIcl = (uint32_t)QFCP_MAX_ICL_UA;
    }
    uint32_t stepIcl = targetIcl;
    /* v2.6.3.0: 65W/67W-class PD/PPS adapters at stable 9V (>= 8.1 V, zero
     * collapse) ramp with 1000 mA steps; 45W keeps the proven 500 mA steps. */
    uint32_t rampStepUa = (uint32_t)QFCP_ICL_STEP_UA;
    if (hvActive && boost27Cap && st->collapse_ceiling_ua == 0 && !collapse &&
        in->power_max_w >= QFCP_POWER_FAST_RAMP_W &&
        in->enable_mode == 1 && st->sc8547_ready != 0 && isPd &&
        normalBand && !st->boost27_hold && tempOk &&
        temp < QFCP_TEMP_BOOST_EXIT_C && allowHv &&
        in->vbus_valid && vbusUv >= (uint32_t)(QFCP_VBUS_STABLE_MV * 1000)) {
        rampStepUa = (uint32_t)QFCP_HIGH_POWER_STEP_UA;
    }
    if (stepIcl > curIcl + rampStepUa) {
        stepIcl = curIcl + rampStepUa;
        qfcp_fast(out, 1500);
    }
    if (st->collapse_ceiling_ua > 0 && (int32_t)stepIcl > st->collapse_ceiling_ua) {
        stepIcl = (uint32_t)st->collapse_ceiling_ua;
    }
    if (hvActive) {
        uint32_t hvCapUa = boost27Cap ? (uint32_t)QFCP_MAX_ICL_UA : (uint32_t)QFCP_LEGACY_ICL_UA;
        if (stepIcl > hvCapUa) stepIcl = hvCapUa;
    }
    if (stepIcl < QFCP_MIN_ICL_UA) stepIcl = QFCP_MIN_ICL_UA;

    int iclDrifted = (in->usb_limit_valid && st->applied_icl_ua > 0 &&
                      (((uint32_t)in->usb_limit_ua + 100000U < stepIcl) ||
                       (stepIcl + 100000U < (uint32_t)in->usb_limit_ua))) ? 1 : 0;
    if (st->applied_icl_ua != (int32_t)stepIcl || (iclDrifted && !collapse)) {
        out->set_icl_ua = (int32_t)stepIcl;
        st->applied_icl_ua = (int32_t)stepIcl;
    }
    if (!st->fcc_init || st->applied_fcc_ua != (int32_t)targetFcc) {
        out->set_fcc_ua = (int32_t)targetFcc;
        st->applied_fcc_ua = (int32_t)targetFcc;
        st->fcc_init = 1;
    }

    st->target_icl_ua = (int32_t)targetIcl;
    st->target_fcc_ua = (int32_t)targetFcc;
    if (hvActive) {
        st->mode = isPd ? FC_MODE_PD_9V : FC_MODE_QC_9V;
    } else if (stepIcl > 500000U || targetFcc > 1000000U) {
        st->mode = FC_MODE_5V_HIGH;
    } else {
        st->mode = FC_MODE_IDLE_5V;
    }
    out->mode = st->mode;

    out->boost27_active = (hvActive && boost27Cap && targetIcl > (uint32_t)QFCP_BOOST_THRESHOLD_UA) ? 1 : 0;
    if (out->boost27_active && prev_target_icl <= (int32_t)QFCP_BOOST_THRESHOLD_UA) out->boost27_enter = 1;
    if (!out->boost27_active && prev_target_icl > (int32_t)QFCP_BOOST_THRESHOLD_UA) out->boost27_leave = 1;

    /* v2.5.2.0: normal 9V/5V policy resumed after leaving legacy 5V mode. */
    if (!st->charge_limit_active) st->cl_legacy_fcc_held = 0;

    /* Keep the ~420 ms fast safety loop alive while 9V is active, thermal is suspended,
     * an ICL collapse ceiling is latched, or temperature/Vbat approaches a safety limit. */
    if (st->hv_stage == FC_HV_ACTIVE_9V || st->thermal_suspended ||
        st->collapse_ceiling_ua > 0 ||
        (tempOk && (temp >= 3500 || temp <= 600)) ||
        (vbattOk && vbattUv >= 4200000U) ||
        st->boost27_hold) {
        qfcp_fast(out, 1500);
    }
    return 0;
}

#endif /* QCOMPOWER_FC_POLICY_H */