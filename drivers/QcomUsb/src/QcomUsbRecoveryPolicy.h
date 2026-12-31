#pragma once
#include "QcomUsbOrientPolicy.h"

/* Only the orientation worker owns this state after START. Callback notifications
 * coalesce. A burst extension alone must never replenish the reset budget. */
#define USB_HS_START       1U
#define USB_HS_WAKE        2U
#define USB_HS_ATTACH      4U
#define USB_HS_ORIENT      8U
#define USB_DP_CHANGE     16U

#define USB_HS_GRACE_MS       500ULL
#define USB_HS_COOLDOWN_MS   5000ULL
#define USB_HS_MAX_ATTEMPTS     1U

#define USB_PORT_CCS  (1U << 0)
#define USB_PORT_PED  (1U << 1)
#define USB_PORT_OCA  (1U << 3)
#define USB_PORT_PR   (1U << 4)
#define USB_PORT_PP   (1U << 9)
#define USB_PORT_WPR  (1U << 31)

/* DWC3 PHY/LPM control bits (GUSB2PHYCFG = 0xC200, GUSB3PIPECTL = 0xC2C0). */
#define USB_DWC3_U2_SUSPHY      (1U << 6)
#define USB_DWC3_U2_ENBLSLPM    (1U << 8)
#define USB_DWC3_U3_SUSPHY      (1U << 17)
#define USB_DWC3_U3_UX_EXIT_PX  (1U << 27)

/* Keep TT-split quirks active for 2 s after a CC attach/orientation event so a
 * dock/device can finish debounce and enumeration before the idle LPM state
 * is allowed to re-engage when no partner shows up. */
#define USB_PHY_ATTACH_HOLD_MS  2000ULL

/* Post-D0 / S0ix resume grace window: USB2 SUSPHY/ENBLSLPM stay strictly
 * disabled for 2 s while an attached hub / banking U-Key settles after wake. */
#define USB_PHY_RESUME_GRACE_MS 2000ULL

/* LPM guard reason bitmask (used for policy decisions + log telemetry). */
#define USB_PHY_GUARD_NONE         0x00U
#define USB_PHY_GUARD_PARTNER      0x01U
#define USB_PHY_GUARD_ATTACH_HOLD  0x02U
#define USB_PHY_GUARD_RESUME_GRACE 0x04U
#define USB_PHY_GUARD_DP_ALT       0x08U
#define USB_PHY_GUARD_FOUR_LANE    0x10U

/* Orientation guard retry budget: 100 retries x 100 ms defer polling = 10 s
 * before dropping the pending port reconcile (a new CC event retries it). */
#define USB_ORIENT_DEFER_MAX    100U

static inline int usb_phy_ports_attached(uint32_t p0, uint32_t p1)
{
    return (((p0 | p1) & (USB_PORT_CCS | USB_PORT_PED)) != 0U);
}

static inline int usb_phy_attach_hold_active(uint64_t now_ms, uint64_t hold_until_ms)
{
    return (hold_until_ms != 0ULL && now_ms < hold_until_ms);
}

static inline int usb_phy_resume_grace_active(uint64_t now_ms, uint64_t grace_until_ms)
{
    return (grace_until_ms != 0ULL && now_ms < grace_until_ms);
}

static inline uint32_t usb_phy_resume_grace_remaining_ms(uint64_t now_ms, uint64_t grace_until_ms)
{
    if (!usb_phy_resume_grace_active(now_ms, grace_until_ms))
        return 0U;
    uint64_t left = grace_until_ms - now_ms;
    return (left > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)left;
}

static inline uint64_t usb_phy_resume_grace_arm(uint64_t now_ms)
{
    if (now_ms > (0xFFFFFFFFFFFFFFFFULL - USB_PHY_RESUME_GRACE_MS))
        return 0xFFFFFFFFFFFFFFFFULL;
    return now_ms + USB_PHY_RESUME_GRACE_MS;
}

/* TT-split / active PHY quirks are required while a partner is attached, a CC
 * attach event is still within its hold window, or DP Alt-Mode owns the combo
 * PHY (preserves the existing DP-adjacent register behavior). */
static inline int usb_phy_active_mode(int ports_attached, int cc_hold, int dp_owned)
{
    return (ports_attached != 0) || (cc_hold != 0) || (dp_owned != 0);
}

static inline uint32_t usb_phy_u2cfg_mask(void)
{
    return USB_DWC3_U2_SUSPHY | USB_DWC3_U2_ENBLSLPM;
}

/* Idle: allow USB2 PHY suspend (SUSPHY) and L1/LPM (ENBLSLPM). */
static inline uint32_t usb_phy_u2cfg_idle(void)
{
    return USB_DWC3_U2_SUSPHY | USB_DWC3_U2_ENBLSLPM;
}

static inline uint32_t usb_phy_u3ctl_mask(void)
{
    return USB_DWC3_U3_SUSPHY | USB_DWC3_U3_UX_EXIT_PX;
}

/* Idle: enable USB3 PIPE suspend (U1/U2/U3); restore boot-default UX_EXIT_PX
 * only when boot had it set, otherwise keep it cleared for LPM stability. */
static inline uint32_t usb_phy_u3ctl_idle(uint32_t boot_u3, int boot_valid)
{
    uint32_t v = USB_DWC3_U3_SUSPHY;
    if (boot_valid != 0 && (boot_u3 & USB_DWC3_U3_UX_EXIT_PX) != 0U)
        v |= USB_DWC3_U3_UX_EXIT_PX;
    return v;
}

typedef struct {
    uint32_t cmd, sts, p0, p1;
} USB_PORTS;

typedef enum {
    USB_HS_NONE, USB_HS_NO_PED, USB_HS_REPEATER, USB_HS_COLD
} USB_HS_REASON;

typedef struct {
    uint64_t burst_until, since, next_allowed;
    unsigned attempts, pending;
    USB_HS_REASON candidate;
    int disconnected, rearm;
} USB_HS_POLICY;

static inline int usb_xhci_layout_valid(uint32_t cap, uint32_t hcs1)
{
    /* Sheng has exactly two root ports, HS followed by SS. */
    return (cap & 0xffU) == 0x20U && (hcs1 >> 24) == 2U;
}

static inline int usb_xhci_ready(USB_PORTS p)
{
    /* USBCMD HCRST/LHCRST/CSS/CRS, USBSTS HSE/SSS/RSS/SRE/CNR/HCE */
    return !(p.cmd & 0x382U) && !(p.sts & 0x1f04U);
}

static inline int usb_hs_port_safe(USB_PORTS p)
{
    /* Never compete with host reset, save/restore, halt, CNR, over-current,
     * or any enabled link (including U3/selective suspend and resume). */
    return usb_xhci_ready(p) && (p.cmd & 1U) && !(p.sts & 1U) &&
           (p.p0 & (USB_PORT_PP | USB_PORT_PED | USB_PORT_PR |
                    USB_PORT_WPR | USB_PORT_OCA)) == USB_PORT_PP;
}

#define USB_ORIENT_PORT_GO          0U
#define USB_ORIENT_PORT_DEFER       1U
#define USB_ORIENT_PORT_ALREADY_UP  2U

static inline uint32_t usb_port_pls(uint32_t portsc)
{
    return (portsc >> 5) & 0xFU;
}

/* Polling(7), Recovery(8), Hot Reset(9), Compliance Mode(10): link training or
 * reset is already in flight on the port. */
static inline int usb_port_pls_busy(uint32_t portsc)
{
    uint32_t pls = usb_port_pls(portsc);
    return (pls >= 7U && pls <= 10U);
}

/* Root Hub bring-up guard (v2.6.5.0): while USBHUB3 is still initializing or
 * resetting USB\ROOT_HUB30, PORTSC sits at PP=0 or PLS=4 (Disabled, e.g. 0x280)
 * instead of RxDetect (PLS=5, 0x2A0). Never touch QMP/PIPE3/PORTSC1 or assert
 * idle SUSPHY during Root Hub reset so USBHUB3 never fails with Code 43. */
static inline int usb_port_hub_initializing(uint32_t portsc)
{
    return (portsc != 0xFFFFFFFFU) &&
           (((portsc & USB_PORT_PP) == 0U) || (usb_port_pls(portsc) == 4U));
}

/* Only issue a SuperSpeed Warm Port Reset (PORTSC1 WPR) when a SuperSpeed
 * partner is actually detected without PED (CCS=1) or stuck in Inactive(6) /
 * Compliance(10). Never blast unsolicited WPR on an empty RxDetect (0x2A0)
 * port (e.g. cold boot or power-only USB-C charger CC event). */
static inline int usb_orient_need_ss_wpr(uint32_t p1)
{
    uint32_t pls = usb_port_pls(p1);
    if ((p1 & (USB_PORT_CCS | USB_PORT_PED)) == (USB_PORT_CCS | USB_PORT_PED))
        return 0;
    if ((p1 & USB_PORT_CCS) != 0U)
        return 1;
    return (pls == 6U || pls == 10U);
}

/* Single-port partner detector: CCS/PED or unreadable MMIO (fail-safe). */
static inline int usb_phy_port_partner_present(uint32_t portsc)
{
    return (portsc == 0xFFFFFFFFU) ||
           ((portsc & (USB_PORT_CCS | USB_PORT_PED)) != 0U);
}

/* Hardened "ANY USB partner/hub/U-Key attached" detector for the USB2 PHY LPM
 * guard. Any CCS/PED on either port, a port reset/warm-reset in flight, busy
 * link training (PLS 7..10), or unreadable MMIO (0xFFFFFFFF) keeps
 * SUSPHY/ENBLSLPM strictly disabled. */
static inline int usb_phy_any_partner_attached(uint32_t p0, uint32_t p1)
{
    if (p0 == 0xFFFFFFFFU || p1 == 0xFFFFFFFFU)
        return 1;
    if (((p0 | p1) & (USB_PORT_CCS | USB_PORT_PED | USB_PORT_PR | USB_PORT_WPR)) != 0U)
        return 1;
    return usb_port_pls_busy(p0) || usb_port_pls_busy(p1);
}

/* Unified LPM guard reason bitmask. Non-zero => active guard (USB2 PHY
 * SUSPHY/ENBLSLPM disabled); zero => idle unplugged LPM may engage. */
static inline uint32_t usb_phy_guard_reasons(uint32_t p0, uint32_t p1,
                                             int dp_alt, int dp_four_lane,
                                             uint64_t now_ms,
                                             uint64_t attach_hold_until_ms,
                                             uint64_t resume_grace_until_ms)
{
    uint32_t r = USB_PHY_GUARD_NONE;
    if (usb_phy_any_partner_attached(p0, p1) != 0)
        r |= USB_PHY_GUARD_PARTNER;
    if (usb_phy_attach_hold_active(now_ms, attach_hold_until_ms) != 0)
        r |= USB_PHY_GUARD_ATTACH_HOLD;
    if (usb_phy_resume_grace_active(now_ms, resume_grace_until_ms) != 0)
        r |= USB_PHY_GUARD_RESUME_GRACE;
    if (dp_alt != 0)
        r |= USB_PHY_GUARD_DP_ALT;
    if (dp_four_lane != 0)
        r |= USB_PHY_GUARD_FOUR_LANE;
    return r;
}

static inline int usb_phy_lpm_guard_active(uint32_t reasons)
{
    return reasons != USB_PHY_GUARD_NONE;
}

/* CC orientation change detector: a valid 1/2 target that differs from the
 * already-programmed QMP orientation. */
static inline int usb_orient_change_pending(uint8_t programmed_ori, int want_ori)
{
    return (want_ori == 1 || want_ori == 2) && ((uint8_t)want_ori != programmed_ori);
}

/* Post-S0ix wake non-destructive SS policy: when waking from S0ix with an
 * already-attached USB 2.0 partner/hub on PORTSC0, no SuperSpeed partner on
 * PORTSC1, and no CC orientation change, suppress the destructive PORTSC1
 * warm reset / PIPE3 soft reset so the USB2 hub/U-Key stays enumerated. */
static inline int usb_s0ix_wake_suppress_ss_reset(int resume_grace,
                                                  int usb2_partner_attached,
                                                  int ss_partner_attached,
                                                  int orient_changed)
{
    return (resume_grace != 0) && (usb2_partner_attached != 0) &&
           (ss_partner_attached == 0) && (orient_changed == 0);
}

/* Hold off the destructive eUSB2 repeater cycle + USB2 PHY soft reset during
 * post-resume grace or CC attach hold while a partner is attached. */
static inline int usb_hs_recovery_holdoff(int resume_grace, int attach_hold,
                                          int partner_attached)
{
    return (partner_attached != 0) && ((resume_grace != 0) || (attach_hold != 0));
}

/* Guard every PORTSC1 (0x430) PP/WPR write and the GUSB3PIPECTL PIPE reset
 * performed by orientation-change handling:
 *  - xHCI must be settled (no HCRST/LHCRST/CSS/CRS, HSE/SSS/RSS/SRE/CNR/HCE),
 *    running, and not halted / host-system-error;
 *  - no port may be over-current or mid-reset (PR/WPR);
 *  - an already-enabled SuperSpeed link (PORTSC1 CCS+PED) must not be touched;
 *  - a connected-but-not-enabled SS port (CCS only) is safe to kick with WPR;
 *  - a USB2-only device on PORTSC0 (CCS+PED, no PR/WPR/OCA) does not block the
 *    SS-only orientation fix (PORTSC1/GUSB3PIPECTL do not disturb PORTSC0). */
static inline unsigned usb_orient_port_action(USB_PORTS p)
{
    if (!usb_xhci_ready(p) || !(p.cmd & 1U) || (p.sts & 0x3U))
        return USB_ORIENT_PORT_DEFER;
    if (p.p1 & (USB_PORT_PR | USB_PORT_WPR | USB_PORT_OCA))
        return USB_ORIENT_PORT_DEFER;
    if ((p.p1 & (USB_PORT_CCS | USB_PORT_PED)) == (USB_PORT_CCS | USB_PORT_PED))
        return USB_ORIENT_PORT_ALREADY_UP;
    if (p.p1 & USB_PORT_PED)
        return USB_ORIENT_PORT_DEFER;
    if (p.p0 & (USB_PORT_PR | USB_PORT_WPR | USB_PORT_OCA))
        return USB_ORIENT_PORT_DEFER;
    if (usb_port_pls_busy(p.p1) || usb_port_pls_busy(p.p0))
        return USB_ORIENT_PORT_DEFER;
    if (usb_port_hub_initializing(p.p0) || usb_port_hub_initializing(p.p1))
        return USB_ORIENT_PORT_DEFER;
    return USB_ORIENT_PORT_GO;
}

/* Stuck-WPR last-resort clear: only when xHCI itself is settled and neither
 * port is enabled/resetting/faulted/training. WPR itself is ignored here
 * because this check runs only after the hardware self-clear wait timed out. */
static inline int usb_orient_wpr_clear_safe(USB_PORTS p)
{
    if (!usb_xhci_ready(p) || !(p.cmd & 1U) || (p.sts & 0x3U))
        return 0;
    if (p.p0 & (USB_PORT_PED | USB_PORT_PR | USB_PORT_OCA))
        return 0;
    if (p.p1 & (USB_PORT_PED | USB_PORT_PR | USB_PORT_OCA))
        return 0;
    if (usb_port_pls_busy(p.p1) || usb_port_pls_busy(p.p0))
        return 0;
    return 1;
}

/* Only the early, halted host can initialize an unpowered, empty port.
 * Live recovery always requires RUN, port power and a settled controller. */
static inline int usb_hs_cold_port(USB_PORTS p)
{
    return usb_xhci_ready(p) && !(p.cmd & 1U) && (p.sts & 1U) &&
           !(p.p0 & (USB_PORT_CCS | USB_PORT_PED | USB_PORT_PR | USB_PORT_WPR | USB_PORT_OCA));
}

static inline void usb_hs_extend_burst(USB_HS_POLICY *s, uint64_t now)
{
    s->burst_until = now + QCOMUSB_BURST_WINDOW_MS;
    /* A new attach may arrive during cooldown. Allow its grace interval
     * to finish without shortening the global cooldown. */
    if (s->next_allowed > now && s->next_allowed + USB_HS_GRACE_MS > s->burst_until)
        s->burst_until = s->next_allowed + USB_HS_GRACE_MS;
}

static inline void usb_hs_event(USB_HS_POLICY *s, uint64_t now, unsigned events)
{
    if ((events & (USB_HS_START | USB_HS_WAKE)) ||
        (s->rearm && (events & (USB_HS_ATTACH | USB_HS_ORIENT)))) {
        s->attempts = 0;
        s->rearm = 0;
    }
    /* Never count an unobserved interval or a previous cable's debounce. */
    if (now >= s->burst_until || (events & ~USB_DP_CHANGE)) {
        s->candidate = USB_HS_NONE;
        s->disconnected = 0;
    }
    usb_hs_extend_burst(s, now);
    s->pending |= events & ~USB_DP_CHANGE;
}

static inline USB_HS_REASON usb_hs_sample(USB_HS_POLICY *s, uint64_t now,
                                          USB_PORTS p, int repeater_bad)
{
    if (now >= s->burst_until || !usb_hs_port_safe(p)) {
        if (now < s->burst_until && usb_xhci_ready(p) &&
            (p.p0 & (USB_PORT_CCS | USB_PORT_PED)) == (USB_PORT_CCS | USB_PORT_PED))
            s->rearm = 1;
        s->candidate = USB_HS_NONE;
        s->disconnected = 0;
        return USB_HS_NONE;
    }

    /* Require a stable disconnect before treating another connect as a
     * new attachment. Ignore transient CCS loss caused by our own reset. */
    if (!(p.p0 & USB_PORT_CCS)) {
        if (!s->disconnected) {
            s->disconnected = 1;
            s->since = now;
            s->candidate = USB_HS_NONE;
        }
        if (now - s->since >= USB_HS_GRACE_MS && !repeater_bad)
            s->rearm = 1;
    } else if (s->disconnected) {
        s->disconnected = 0;
        s->candidate = USB_HS_NONE;
    }

    /* CSC is sticky even for detach. Disabled/RxDetect alone is also
     * insufficient. Require continuous CCS without PED or a verified
     * repeater fault. PR belongs to xHCI and always restarts debounce. */
    USB_HS_REASON reason = (p.p0 & USB_PORT_CCS) ? USB_HS_NO_PED :
                           (repeater_bad ? USB_HS_REPEATER : USB_HS_NONE);
    if (reason != s->candidate) {
        s->candidate = reason;
        s->since = now;
    }
    if (!reason || now - s->since < USB_HS_GRACE_MS ||
        now < s->next_allowed || s->attempts >= USB_HS_MAX_ATTEMPTS)
        return USB_HS_NONE;
    return reason;
}

static inline void usb_hs_charge(USB_HS_POLICY *s, uint64_t now)
{
    s->rearm = 0;
    ++s->attempts; /* Failed attempts count too. */
    s->next_allowed = now + USB_HS_COOLDOWN_MS;
    s->candidate = USB_HS_NONE;
    s->disconnected = 0;
}
