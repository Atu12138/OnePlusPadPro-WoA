#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "QcomUsbRecoveryPolicy.h"

static USB_PORTS make_ports(uint32_t cmd, uint32_t sts, uint32_t p0, uint32_t p1)
{
    USB_PORTS p;
    p.cmd = cmd;
    p.sts = sts;
    p.p0 = p0;
    p.p1 = p1;
    return p;
}

/* Simulate the actual GUSB2PHYCFG write performed by usb_apply_quirks():
 * guard active clears SUSPHY/ENBLSLPM; idle installs usb_phy_u2cfg_idle(). */
static uint32_t sim_u2cfg(uint32_t cur, int guard_active)
{
    uint32_t mask = usb_phy_u2cfg_mask();
    if (guard_active)
        return (cur & ~mask); /* usb_ensure_bits(mask, 0) */
    return (cur & ~mask) | usb_phy_u2cfg_idle();
}

static void test_post_d0_resume_grace_window(void)
{
    /* Grace window is ~2000 ms */
    assert(USB_PHY_RESUME_GRACE_MS == 2000ULL);

    uint64_t until = usb_phy_resume_grace_arm(1000ULL);
    assert(until == 3000ULL);
    assert(usb_phy_resume_grace_active(1000ULL, until));
    assert(usb_phy_resume_grace_active(2999ULL, until));
    assert(!usb_phy_resume_grace_active(3000ULL, until));
    assert(!usb_phy_resume_grace_active(3001ULL, until));
    assert(!usb_phy_resume_grace_active(1000ULL, 0ULL));

    /* Remaining ms countdown */
    assert(usb_phy_resume_grace_remaining_ms(1000ULL, until) == 2000U);
    assert(usb_phy_resume_grace_remaining_ms(2999ULL, until) == 1U);
    assert(usb_phy_resume_grace_remaining_ms(3000ULL, until) == 0U);
    assert(usb_phy_resume_grace_remaining_ms(999ULL, 0ULL) == 0U);

    /* Zero-time arm and saturation / clamping */
    assert(usb_phy_resume_grace_arm(0ULL) == 2000ULL);
    assert(usb_phy_resume_grace_arm(0xFFFFFFFFFFFFFFFFULL) == 0xFFFFFFFFFFFFFFFFULL);
    assert(usb_phy_resume_grace_arm(0xFFFFFFFFFFFFFFFFULL - 10ULL) == 0xFFFFFFFFFFFFFFFFULL);
    assert(usb_phy_resume_grace_remaining_ms(0ULL, 0xFFFFFFFFFFFFFFFFULL) == 0xFFFFFFFFU);
}

static void test_partner_attached_lpm_holdoff(void)
{
    const uint32_t rxdetect = 5U << 5;
    const uint32_t idle0 = USB_PORT_PP | rxdetect;
    const uint32_t idle1 = USB_PORT_PP | rxdetect;

    /* Idle unplugged ports are the only state allowed to enter idle LPM */
    assert(!usb_phy_any_partner_attached(idle0, idle1));
    assert(!usb_phy_port_partner_present(idle0));
    assert(usb_phy_guard_reasons(idle0, idle1, 0, 0, 10000ULL, 0ULL, 0ULL) == USB_PHY_GUARD_NONE);
    assert(!usb_phy_lpm_guard_active(USB_PHY_GUARD_NONE));

    /* Any attached partner/hub/U-Key signal holds LPM off */
    assert(usb_phy_any_partner_attached(idle0 | USB_PORT_CCS, idle1));
    assert(usb_phy_any_partner_attached(idle0 | USB_PORT_PED, idle1));
    assert(usb_phy_any_partner_attached(idle0, idle1 | USB_PORT_CCS));
    assert(usb_phy_any_partner_attached(idle0, idle1 | USB_PORT_PED));
    assert(usb_phy_any_partner_attached(idle0 | USB_PORT_PR, idle1));
    assert(usb_phy_any_partner_attached(idle0 | USB_PORT_WPR, idle1));
    assert(usb_phy_any_partner_attached(idle0, idle1 | USB_PORT_PR));
    assert(usb_phy_any_partner_attached(idle0, idle1 | USB_PORT_WPR));
    assert(usb_phy_any_partner_attached(0xFFFFFFFFU, idle1));
    assert(usb_phy_any_partner_attached(idle0, 0xFFFFFFFFU));
    assert(usb_phy_port_partner_present(0xFFFFFFFFU));

    for (unsigned pls = 0; pls < 16U; ++pls) {
        uint32_t busy_p = USB_PORT_PP | (pls << 5);
        int expect = (pls >= 7U && pls <= 10U);
        assert(usb_phy_any_partner_attached(busy_p, idle1) == expect);
        assert(usb_phy_any_partner_attached(idle0, busy_p) == expect);
    }

    /* Old PR-only helper semantics preserved for backwards compatibility */
    assert(!usb_phy_ports_attached(USB_PORT_PR, USB_PORT_PR));
    assert(usb_phy_ports_attached(USB_PORT_CCS, 0U));

    /* Attach hold window keeps LPM off even with empty ports */
    assert(usb_phy_guard_reasons(idle0, idle1, 0, 0, 10000ULL, 12000ULL, 0ULL) ==
           USB_PHY_GUARD_ATTACH_HOLD);
    assert(usb_phy_guard_reasons(idle0, idle1, 0, 0, 12000ULL, 12000ULL, 0ULL) ==
           USB_PHY_GUARD_NONE);

    /* Post-D0 resume grace keeps LPM off even with empty ports */
    assert(usb_phy_guard_reasons(idle0, idle1, 0, 0, 10000ULL, 0ULL, 10001ULL) ==
           USB_PHY_GUARD_RESUME_GRACE);
    assert(usb_phy_guard_reasons(idle0, idle1, 0, 0, 11000ULL, 0ULL, 10001ULL) ==
           USB_PHY_GUARD_NONE);

    /* Combined reason mask and every bit individually activates guard */
    uint32_t all = usb_phy_guard_reasons(idle0 | USB_PORT_CCS | USB_PORT_PED,
                                         idle1, 1, 1, 11000ULL, 12000ULL, 13000ULL);
    assert(all == (USB_PHY_GUARD_PARTNER | USB_PHY_GUARD_ATTACH_HOLD |
                   USB_PHY_GUARD_RESUME_GRACE | USB_PHY_GUARD_DP_ALT |
                   USB_PHY_GUARD_FOUR_LANE));
    assert(all == 0x1FU);
    assert(usb_phy_lpm_guard_active(all));
    for (unsigned bit = 0; bit < 5U; ++bit)
        assert(usb_phy_lpm_guard_active(1U << bit));

    /* USB 1.1/2.0 banking U-Key behind a USB3 hub TT: PORTSC0 CCS+PED or
     * CCS-only enumeration both keep SUSPHY/ENBLSLPM strictly cleared.
     * Register-level check with boot value that had LPM bits set. */
    uint32_t boot_u2 = 0x00000000U | USB_DWC3_U2_SUSPHY | USB_DWC3_U2_ENBLSLPM | 0x00000100U;
    uint32_t ukey_guard = usb_phy_guard_reasons(idle0 | USB_PORT_CCS | USB_PORT_PED,
                                                idle1, 0, 0, 5000ULL, 0ULL, 0ULL);
    assert(ukey_guard == USB_PHY_GUARD_PARTNER);
    assert(usb_phy_lpm_guard_active(ukey_guard));
    uint32_t active_cfg = sim_u2cfg(boot_u2, usb_phy_lpm_guard_active(ukey_guard));
    assert((active_cfg & usb_phy_u2cfg_mask()) == 0U);
    assert((active_cfg & ~usb_phy_u2cfg_mask()) == (boot_u2 & ~usb_phy_u2cfg_mask()));

    uint32_t enumerate_guard = usb_phy_guard_reasons(idle0 | USB_PORT_CCS,
                                                     idle1, 0, 0, 5000ULL, 0ULL, 0ULL);
    assert(enumerate_guard == USB_PHY_GUARD_PARTNER);

    /* Hub detach -> idle allows LPM back in */
    uint32_t unplugged = usb_phy_guard_reasons(idle0, idle1, 0, 0, 9000ULL, 0ULL, 0ULL);
    assert(unplugged == USB_PHY_GUARD_NONE);
    uint32_t idle_cfg = sim_u2cfg(active_cfg, usb_phy_lpm_guard_active(unplugged));
    assert((idle_cfg & usb_phy_u2cfg_mask()) == usb_phy_u2cfg_idle());
    assert(usb_phy_u2cfg_idle() == (USB_DWC3_U2_SUSPHY | USB_DWC3_U2_ENBLSLPM));
}

static void test_s0ix_non_destructive_wake(void)
{
    const uint32_t rxdetect = 5U << 5;
    const uint32_t usb2_up = USB_PORT_PP | USB_PORT_CCS | USB_PORT_PED | rxdetect;
    const uint32_t ss_empty = USB_PORT_PP | rxdetect;

    /* Orientation change detector */
    assert(!usb_orient_change_pending(1U, 1));
    assert(!usb_orient_change_pending(2U, 2));
    assert(usb_orient_change_pending(1U, 2));
    assert(usb_orient_change_pending(2U, 1));
    assert(usb_orient_change_pending(0U, 1));
    assert(usb_orient_change_pending(0U, 2));
    assert(!usb_orient_change_pending(1U, 0));
    assert(!usb_orient_change_pending(1U, 3));
    assert(!usb_orient_change_pending(1U, -1));

    /* Exhaustive 16-case matrix: suppress only on grace + USB2 partner +
     * no SS partner + no orientation change. */
    for (unsigned g = 0; g < 2U; ++g)
        for (unsigned u2 = 0; u2 < 2U; ++u2)
            for (unsigned ss = 0; ss < 2U; ++ss)
                for (unsigned oc = 0; oc < 2U; ++oc) {
                    int got = usb_s0ix_wake_suppress_ss_reset((int)g, (int)u2, (int)ss, (int)oc);
                    int want = (g && u2 && !ss && !oc);
                    assert(got == want);
                }

    /* S0ix wake with USB2 hub + banking U-Key attached on PORTSC0, empty
     * SuperSpeed port, no CC orientation change -> skip PORTSC1 warm reset. */
    int usb2_att = usb_phy_port_partner_present(usb2_up);
    int ss_att = usb_phy_port_partner_present(ss_empty);
    int ori_chg = usb_orient_change_pending(1U, 1);
    assert(usb2_att && !ss_att && !ori_chg);
    assert(usb_s0ix_wake_suppress_ss_reset(1, usb2_att, ss_att, ori_chg));
    /* Outside grace, or when orientation actually changed, existing
     * xHCI-guarded orientation switch runs untouched. */
    assert(!usb_s0ix_wake_suppress_ss_reset(0, usb2_att, ss_att, ori_chg));
    assert(!usb_s0ix_wake_suppress_ss_reset(1, usb2_att, ss_att,
                                            usb_orient_change_pending(1U, 2)));
    /* A SuperSpeed hub/device needing bring-up disables suppression */
    assert(!usb_s0ix_wake_suppress_ss_reset(1, usb2_att, 1,
                                            usb_orient_change_pending(1U, 1)));
    assert(!usb_s0ix_wake_suppress_ss_reset(1, 0, ss_att, 0));

    /* v2.6.3.0 xHCI-guarded orientation logic stays intact: attached USB2
     * partner does not block guarded SS orientation action; empty SS port
     * is GO; live SS link is ALREADY_UP; busy xHCI/halted defers. */
    USB_PORTS p = make_ports(0x2005U, 0U, usb2_up, ss_empty);
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_GO);
    USB_PORTS ss_up = p;
    ss_up.p1 |= USB_PORT_CCS | USB_PORT_PED;
    assert(usb_orient_port_action(ss_up) == USB_ORIENT_PORT_ALREADY_UP);
    USB_PORTS xhci_busy = p;
    xhci_busy.cmd |= 0x2U; /* HCRST */
    assert(usb_orient_port_action(xhci_busy) == USB_ORIENT_PORT_DEFER);
    USB_PORTS port_reset = p;
    port_reset.p1 |= USB_PORT_WPR;
    assert(usb_orient_port_action(port_reset) == USB_ORIENT_PORT_DEFER);

    /* DP Alt-Mode owns PHY -> guard stays active regardless of ports */
    uint32_t dp_guard = usb_phy_guard_reasons(ss_empty, ss_empty, 1, 1,
                                              5000ULL, 0ULL, 0ULL);
    assert(dp_guard == (USB_PHY_GUARD_DP_ALT | USB_PHY_GUARD_FOUR_LANE));
    assert(usb_phy_lpm_guard_active(dp_guard));

    /* HS recovery holdoff during grace / attach hold when partner present */
    assert(!usb_hs_recovery_holdoff(0, 0, 0));
    assert(!usb_hs_recovery_holdoff(1, 1, 0));
    assert(usb_hs_recovery_holdoff(1, 0, 1));
    assert(usb_hs_recovery_holdoff(0, 1, 1));
    assert(usb_hs_recovery_holdoff(1, 1, 1));
    assert(!usb_hs_recovery_holdoff(0, 0, 1)); /* normal recovery still allowed */
}

static void test_idle_unplugged_lpm_engagement(void)
{
    const uint32_t rxdetect = 5U << 5;
    const uint32_t idle0 = USB_PORT_PP | rxdetect;
    const uint32_t idle1 = USB_PORT_PP | rxdetect;
    const uint32_t boot_u3 = USB_DWC3_U3_SUSPHY | USB_DWC3_U3_UX_EXIT_PX;

    /* S0ix resume timeline: grace strictly blocks LPM for 2000 ms even with
     * no partner attached, then idle unplugged LPM engages at t = resume+2000. */
    uint64_t resume_t = 50000ULL;
    uint64_t grace_until = usb_phy_resume_grace_arm(resume_t);
    assert(grace_until == 52000ULL);

    for (uint64_t t = resume_t; t < grace_until; t += 250ULL) {
        uint32_t r = usb_phy_guard_reasons(idle0, idle1, 0, 0, t, 0ULL, grace_until);
        assert(r == USB_PHY_GUARD_RESUME_GRACE);
        assert(usb_phy_lpm_guard_active(r));
        uint32_t cfg = sim_u2cfg(boot_u3, usb_phy_lpm_guard_active(r));
        /* (boot_u3 only used as arbitrary boot-pattern bits here) */
        assert((cfg & usb_phy_u2cfg_mask()) == 0U);
    }
    uint32_t r_idle = usb_phy_guard_reasons(idle0, idle1, 0, 0, grace_until, 0ULL, grace_until);
    assert(r_idle == USB_PHY_GUARD_NONE);
    assert(!usb_phy_lpm_guard_active(r_idle));
    uint32_t cfg_idle = sim_u2cfg(0xDEADBEEFU, usb_phy_lpm_guard_active(r_idle));
    assert((cfg_idle & usb_phy_u2cfg_mask()) == (USB_DWC3_U2_SUSPHY | USB_DWC3_U2_ENBLSLPM));
    assert(usb_phy_u3ctl_idle(boot_u3, 1) == (USB_DWC3_U3_SUSPHY | USB_DWC3_U3_UX_EXIT_PX));
    assert(usb_phy_u3ctl_idle(0U, 1) == USB_DWC3_U3_SUSPHY);

    /* U-Key plug-in after grace immediately re-arms the active guard, holds
     * indefinitely while attached (no timeout), and releases on unplug. */
    uint64_t t_attach = 52100ULL;
    uint32_t attached = usb_phy_guard_reasons(idle0 | USB_PORT_CCS, idle1,
                                              0, 0, t_attach, 0ULL, grace_until);
    assert(attached == USB_PHY_GUARD_PARTNER);
    assert(usb_phy_lpm_guard_active(attached));
    uint32_t still_attached = usb_phy_guard_reasons(idle0 | USB_PORT_CCS | USB_PORT_PED,
                                                    idle1, 0, 0, 60000ULL, 0ULL, grace_until);
    assert(still_attached == USB_PHY_GUARD_PARTNER);
    uint32_t detached = usb_phy_guard_reasons(idle0, idle1, 0, 0, 60001ULL, 0ULL, grace_until);
    assert(detached == USB_PHY_GUARD_NONE);
    assert((sim_u2cfg(0xFFFFFFFFU, usb_phy_lpm_guard_active(detached)) & usb_phy_u2cfg_mask()) ==
           usb_phy_u2cfg_idle());

    /* CC attach debounce hold then idle expiry */
    uint64_t hold_until = 70000ULL + USB_PHY_ATTACH_HOLD_MS;
    uint32_t hold = usb_phy_guard_reasons(idle0, idle1, 0, 0, 71999ULL, hold_until, 0ULL);
    assert(hold == USB_PHY_GUARD_ATTACH_HOLD);
    assert(!usb_phy_lpm_guard_active(usb_phy_guard_reasons(idle0, idle1, 0, 0,
                                                            72000ULL, hold_until, 0ULL)));

    /* Port in reset / busy PLS is never treated as idle unplugged */
    assert(usb_phy_lpm_guard_active(usb_phy_guard_reasons(idle0 | USB_PORT_PR, idle1,
                                                          0, 0, 80000ULL, 0ULL, 0ULL)));
    assert(usb_phy_lpm_guard_active(usb_phy_guard_reasons(idle0, USB_PORT_PP | (8U << 5),
                                                          0, 0, 80000ULL, 0ULL, 0ULL)));
}

int main(void)
{
    test_post_d0_resume_grace_window();
    test_partner_attached_lpm_holdoff();
    test_s0ix_non_destructive_wake();
    test_idle_unplugged_lpm_engagement();
    puts("[PASS] test_usb_s0ix_wake_policy_host: post-D0 grace + partner LPM holdoff + non-destructive S0ix wake + idle LPM passed!");
    return 0;
}
