#include <assert.h>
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

static void test_phy_lpm_policy(void)
{
    /* Partner detection: CCS or PED on either port means attached/active */
    assert(!usb_phy_ports_attached(0U, 0U));
    assert(!usb_phy_ports_attached(USB_PORT_PR, USB_PORT_PR));
    assert(usb_phy_ports_attached(USB_PORT_CCS, 0U));
    assert(usb_phy_ports_attached(USB_PORT_PED, 0U));
    assert(usb_phy_ports_attached(0U, USB_PORT_CCS));
    assert(usb_phy_ports_attached(0U, USB_PORT_PED));
    assert(usb_phy_ports_attached(0xFFFFFFFFU, 0xFFFFFFFFU));

    /* CC attach hold window */
    assert(!usb_phy_attach_hold_active(0ULL, 0ULL));
    assert(!usb_phy_attach_hold_active(2000ULL, 2000ULL));
    assert(!usb_phy_attach_hold_active(2001ULL, 2000ULL));
    assert(usb_phy_attach_hold_active(0ULL, 1ULL));
    assert(usb_phy_attach_hold_active(1999ULL, 2000ULL));

    /* Active TT-split mode iff attached / hold / DP owns combo PHY */
    assert(!usb_phy_active_mode(0, 0, 0));
    assert(usb_phy_active_mode(1, 0, 0));
    assert(usb_phy_active_mode(0, 1, 0));
    assert(usb_phy_active_mode(0, 0, 1));
    assert(usb_phy_active_mode(1, 1, 1));

    /* Idle targets set USB2 SUSPHY+ENBLSLPM and USB3 PIPE SUSPHY */
    assert(usb_phy_u2cfg_mask() == (USB_DWC3_U2_SUSPHY | USB_DWC3_U2_ENBLSLPM));
    assert(usb_phy_u2cfg_idle() == (USB_DWC3_U2_SUSPHY | USB_DWC3_U2_ENBLSLPM));
    assert(usb_phy_u3ctl_mask() == (USB_DWC3_U3_SUSPHY | USB_DWC3_U3_UX_EXIT_PX));
    assert(usb_phy_u3ctl_idle(0U, 1) == USB_DWC3_U3_SUSPHY);
    assert(usb_phy_u3ctl_idle(USB_DWC3_U3_UX_EXIT_PX, 1) ==
           (USB_DWC3_U3_SUSPHY | USB_DWC3_U3_UX_EXIT_PX));
    assert(usb_phy_u3ctl_idle(USB_DWC3_U3_UX_EXIT_PX, 0) == USB_DWC3_U3_SUSPHY);
    assert(usb_phy_u3ctl_idle(0xFFFFFFFFU, 1) ==
           (USB_DWC3_U3_SUSPHY | USB_DWC3_U3_UX_EXIT_PX));
}

static void test_orient_port_guard(void)
{
    const uint32_t rxdetect = 5U << 5;
    USB_PORTS idle = make_ports(0x2005U, 0U,
                                USB_PORT_PP | rxdetect,
                                USB_PORT_PP | rxdetect);
    USB_PORTS p;

    /* Empty settled host: safe to program PP/WPR */
    assert(usb_orient_port_action(idle) == USB_ORIENT_PORT_GO);
    assert(usb_orient_wpr_clear_safe(idle));

    /* Connected but not enabled SS port: CCS alone is safe to kick with WPR */
    USB_PORTS ss_connecting = idle;
    ss_connecting.p1 |= USB_PORT_CCS;
    assert(usb_orient_port_action(ss_connecting) == USB_ORIENT_PORT_GO);

    /* Live enabled SS link: never disturb it unless over-current/reset is flagged */
    USB_PORTS ss_up = idle;
    ss_up.p1 |= USB_PORT_CCS | USB_PORT_PED;
    assert(usb_orient_port_action(ss_up) == USB_ORIENT_PORT_ALREADY_UP);
    p = ss_up;
    p.p1 |= USB_PORT_OCA;
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    p = ss_up;
    p.p1 |= USB_PORT_PR;
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    p = ss_up;
    p.p1 = (p.p1 & ~(USB_PORT_CCS | USB_PORT_PED)) | USB_PORT_PED; /* PED without CCS */
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);

    /* USB2-only device enabled on PORTSC0 must not deadlock SS orientation */
    USB_PORTS usb2_up = idle;
    usb2_up.p0 |= USB_PORT_CCS | USB_PORT_PED;
    assert(usb_orient_port_action(usb2_up) == USB_ORIENT_PORT_GO);

    /* xHCI controller busy/reset/halt/error states always defer */
    for (unsigned i = 0; i < 32U; ++i) {
        USB_PORTS p = idle;
        p.cmd |= (1U << i);
        if ((1U << i) & (0x382U | 0U)) {
            assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
            assert(!usb_orient_wpr_clear_safe(p));
        }
        p = idle;
        p.sts |= (1U << i);
        if ((1U << i) & 0x1f07U) { /* HCH(0)/HSE(1) + EINT + SSS/RSS/SRE/CNR/HCE */
            assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
            assert(!usb_orient_wpr_clear_safe(p));
        }
    }
    p = idle;
    p.cmd &= ~1U; /* RUN=0 */
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    assert(!usb_orient_wpr_clear_safe(p));

    /* SS port reset/over-current/WPR already in progress: defer */
    for (unsigned i = 0; i < 32U; ++i) {
        p = idle;
        p.p1 |= (1U << i);
        if ((1U << i) & (USB_PORT_PED | USB_PORT_PR | USB_PORT_WPR | USB_PORT_OCA))
            assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
        else if ((1U << i) == USB_PORT_CCS)
            assert(usb_orient_port_action(p) == USB_ORIENT_PORT_GO);
        else if ((1U << i) == USB_PORT_PP)
            assert(usb_orient_port_action(p) == USB_ORIENT_PORT_GO);
    }
    p = idle;
    p.p1 |= USB_PORT_PED; /* PED without CCS is inconsistent: defer */
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);

    /* HS port reset/WPR/over-current: xHCI busy, defer (but PED alone allowed) */
    p = idle;
    p.p0 |= USB_PORT_PR | USB_PORT_CCS;
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    p = idle;
    p.p0 |= USB_PORT_WPR;
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    p = idle;
    p.p0 |= USB_PORT_OCA;
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    assert(!usb_orient_wpr_clear_safe(p));

    /* PLS Disabled(4)/Polling(7)/Recovery(8)/HotReset(9)/Compliance(10) on either port: defer */
    for (unsigned pls = 0; pls < 16U; ++pls) {
        int expect_defer = (pls == 4U) || (pls >= 7U && pls <= 10U);
        p = idle;
        p.p1 = USB_PORT_PP | (pls << 5);
        unsigned act = usb_orient_port_action(p);
        assert(expect_defer ? (act == USB_ORIENT_PORT_DEFER)
                            : (act == USB_ORIENT_PORT_GO));
        p = idle;
        p.p0 = USB_PORT_PP | (pls << 5);
        act = usb_orient_port_action(p);
        assert(expect_defer ? (act == USB_ORIENT_PORT_DEFER)
                            : (act == USB_ORIENT_PORT_GO));
    }

    /* v2.6.5.0: Root Hub boot-init guard (PP=0 or PLS=4 Disabled = 0x280) defers */
    p = idle;
    p.p0 = 0x00000280U; p.p1 = 0x00000280U;
    assert(usb_port_hub_initializing(p.p0));
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    p = idle;
    p.p1 = rxdetect; /* PP=0 */
    assert(usb_port_hub_initializing(p.p1));
    assert(usb_orient_port_action(p) == USB_ORIENT_PORT_DEFER);
    assert(!usb_port_hub_initializing(USB_PORT_PP | rxdetect));

    /* v2.6.5.0: Never blast WPR on an empty RxDetect (0x2A0) port; only CCS=1 or Inactive/Compliance */
    assert(!usb_orient_need_ss_wpr(USB_PORT_PP | rxdetect));
    assert(!usb_orient_need_ss_wpr(USB_PORT_PP | USB_PORT_CCS | USB_PORT_PED));
    assert(usb_orient_need_ss_wpr(USB_PORT_PP | rxdetect | USB_PORT_CCS));
    assert(usb_orient_need_ss_wpr(USB_PORT_PP | (6U << 5)));  /* Inactive */
    assert(usb_orient_need_ss_wpr(USB_PORT_PP | (10U << 5))); /* Compliance */

    /* Stuck-WPR clear guard ignores WPR itself but refuses busy xHCI/port/PLS */
    p = idle;
    p.p1 |= USB_PORT_WPR;
    assert(usb_orient_wpr_clear_safe(p));
    p = idle;
    p.p1 = (p.p1 & ~(0xFU << 5)) | (9U << 5) | USB_PORT_WPR; /* still hot resetting */
    assert(!usb_orient_wpr_clear_safe(p));
    p = idle;
    p.p1 |= USB_PORT_PR;
    assert(!usb_orient_wpr_clear_safe(p));
    p = idle;
    p.p0 |= USB_PORT_PED;
    assert(!usb_orient_wpr_clear_safe(p));
    p = idle;
    p.cmd |= (1U << 9); /* LHCRST/CRS busy */
    assert(!usb_orient_wpr_clear_safe(p));
}

int main(void)
{
    test_phy_lpm_policy();
    test_orient_port_guard();
    puts("[PASS] test_usb_phy_policy_host: idle PHY LPM + xHCI-guarded PORTSC1 assertions passed!");
    return 0;
}