#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint32_t ULONG, BOOLEAN, KIRQL;
#define TRUE 1
#define FALSE 0
#include "sm8550_thermal_policy.h"
#include "sm8550_perf_policy.h"
#define EPSS_XO_KHZ 19200U
#define EPSS_GPLL_HALF_KHZ 300000U
#define EPSS_REG_DCVS_CTRL 0xb0U
#define EPSS_REG_ENABLE 0U
#define EPSS_REG_LUT_BASE 0x100U
#define EPSS_REG_LUT_ROW_SIZE 4U
#define EPSS_MAX_LUT_ENTRIES 40U
#define EPSS_REG_DOMAIN_STATE 0x20U
#define EPSS_REG_PERF_STATE 0x320U
#define EPSS_REG_L3_VOTE 0x90U
#define PERF_DOMAINS 5U
#define PERF_CPU_DOMAINS 4U
#define PERF_DC_CEIL_PCT 85U
#define PERF_DC_SAVER_CEIL_PCT 70U
#define PERF_OFF_CEIL_PCT 10U
#define PERF_DC_TRIP_BIAS_MC (-5000)
#define PERF_SAVER_TRIP_BIAS_MC (-8000)
static const unsigned g_DomainCpus[5]={1,2,2,1,3};
static ULONG hw, mult, reads, writes, last, irq_reads, l3_writes, last_l3;
static const ULONG rows[] = {0x4005001f,0x4005009a,0x400100a6,0x400100a6};
static KIRQL KeAcquireSpinLockRaiseToDpc(ULONG *l) {assert(!*l);return ++*l;}
static void KeReleaseSpinLock(ULONG *l,KIRQL irql){assert(*l==1 && irql==1);--*l;}
static ULONG mmio_read32(volatile void *p,ULONG off){
    assert(p);
    if (off==0 || off==0xb0) return 1;
    if (off>=0x100 && off<0x110 && !(off%4)) return rows[(off-0x100)/4];
    if (off==0x30c) { irq_reads++; return 4; }
    assert(p && (off==0x20 || off==0x320));reads++;return off==0x320?hw:mult;
}
static void mmio_write32(volatile void *p,ULONG off,ULONG val){
    assert(p && (off==0x320 || off==0x90));
    writes++;
    if (off==0x90) { l3_writes++; last_l3=val; }
    else last=val;
}
/* TYPES */
typedef struct {
    ULONG lut_count[5],lut_khz[5][40],best_requestable[5],per_core_dcvs[5],current_level[5];
    ULONG pending_idx[5],retried[5],vote_lock,cluster_cool_st[5],prime_cap_khz,user_ceiling_pct;
    ULONG thermal_zone,thermal_profile,in_standby,display_off,stopping,lmh_hw_khz[5];
    ULONG on_battery,power_saver,wake_boost_floor_pct;
    int32_t cluster_temp_mc[5],max_temp_mc;
    volatile void *epss_va[5];
    EPSS_REPORT report;
#ifdef IOCTL_PERF_GET_LUT
    EPSS_DETAILS details;
    ULONG sample_irq;
#endif
} PERF_EXT;
/* DRV */
static void test_table(void) {
    PERF_EXT e={0};
    for (unsigned i=0;i<5;i++) e.epss_va[i]=&e;
    discover_epss_luts(&e);
    /* The highest Prime row is boost-marked and remains requestable. */
    assert(e.lut_count[3]==3 && e.best_requestable[3]==2 && e.lut_khz[3][2]==3187200);
    /* Profile 0/1 caps snap this tiny 3-row LUT to min; Profile 2 is uncapped. */
    assert(compute_domain_max_idx(&e,3,100)==0);
    e.thermal_profile=1;
    assert(compute_domain_max_idx(&e,3,100)==0);
    e.thermal_profile=2;
    assert(compute_domain_max_idx(&e,3,100)==2);
    assert(irq_reads==0 && writes==0);
#ifdef IOCTL_PERF_GET_LUT
    EPSS_DETAIL *p=&e.details.cpu[2];
    assert(p->per_core==1 && p->count==3 && p->raw[2]==rows[2] && p->raw[3]==0);
    assert(!epss_take_sample(&e));
    e.user_ceiling_pct=100; e.current_level[3]=hw=2; mult=154;
    observe_epss(&e,3,2,100,FALSE);
    assert(!p->sample.sequence && !irq_reads);
    assert(epss_request_sample(&e) && epss_request_sample(&e));
    assert(epss_take_sample(&e) && !epss_take_sample(&e));
    observe_epss(&e,3,2,100,TRUE);
    assert(irq_reads==1 && !writes && p->intr_status==4 && p->domain_state==154);
    assert(p->sample.sequence==2 && p->sample.domain_khz==2956800 && p->ceiling_khz==3187200);
    e.in_standby=1; assert(!epss_request_sample(&e));
    observe_epss(&e,3,2,100,TRUE); assert(irq_reads==1);
    e.in_standby=0;assert(epss_request_sample(&e));e.stopping=1;
    assert(!epss_take_sample(&e));e.stopping=0;assert(!epss_take_sample(&e));
    puts("PASS: cached LUT, terminal row, one-shot IRQ status, idle, stop, no writes");
#endif
}
#ifdef IOCTL_PERF_GET_LUT
#define observe_epss(e,d,t,b) observe_epss(e,d,t,b,FALSE)
#endif
static void test_profile_retry(ULONG profile, int32_t trip0, int expect_retry) {
    PERF_EXT e={0};
    e.epss_va[3]=&e; e.lut_count[3]=3; e.best_requestable[3]=2;
    e.lut_khz[3][0]=595200; e.lut_khz[3][1]=2956800; e.lut_khz[3][2]=3187200;
    e.user_ceiling_pct=100; e.thermal_profile=profile;
    e.current_level[3]=2; hw=1; mult=154;
    e.cluster_temp_mc[3]=e.max_temp_mc=trip0;
    unsigned before=writes;
    for(int i=0;i<3;i++) observe_epss(&e,3,2,100);
    assert(writes==before && !e.report.cpu[2].retries);
    e.cluster_temp_mc[3]=e.max_temp_mc=trip0-1;
    for(int i=0;i<3;i++) observe_epss(&e,3,2,100);
    if (expect_retry) {
        assert(writes==before+1 && last==2 && e.report.cpu[2].retries==1);
    } else {
        /* Profile cap means index 2 is not the computed ceiling: no retry, no write. */
        assert(compute_domain_max_idx(&e,3,100) != 2);
        assert(writes==before && !e.report.cpu[2].retries);
    }
}

static const ULONG kL3Lut[] = {307200,499200,844800,1036800,1248000,1440000,1651200,1843200,2035200};
static const ULONG kA520Lut[] = {307200,364800,460800,556800,672000,787200,902400,1017600,1132800,1248000,1344000,1440000,1459200,1536000,1574400,1651200,1689600,1747200,1804800,1843200,1920000,1939200,2035200,2150400,2265600};
static const ULONG kA720Lut[] = {460800,614400,806400,960000,1036800,1152000,1267200,1382400,1497600,1612800,1708800,1824000,1920000,2035200,2131200,2246400,2304000,2400000,2515200,2630400,2764800,2841600,2956800,3072000,3148800};
static const ULONG kX4Lut[] = {480000,595200,729600,844800,1017600,1190400,1363200,1555200,1670400,1804800,1939200,2073600,2208000,2342400,2457600,2572800,2688000,2803200,2937600,3052800,3187200,3302400};

static void load_profile_luts(PERF_EXT *e) {
    static const ULONG *tbl[5] = {kL3Lut,kA520Lut,kA720Lut,kX4Lut,kA720Lut};
    static const ULONG cnt[5] = {9U,25U,25U,22U,25U};
    for (unsigned d=0; d<5; d++) {
        e->lut_count[d]=cnt[d];
        e->best_requestable[d]=cnt[d]-1U;
        for (unsigned i=0; i<cnt[d]; i++) e->lut_khz[d][i]=tbl[d][i];
    }
}

static void test_profile_all_domain_caps(void) {
    PERF_EXT e={0};
    for (unsigned i=0;i<5;i++) e.epss_va[i]=&e;
    load_profile_luts(&e);
    e.user_ceiling_pct=100;
    static const ULONG exp[3][5] = {
        { 844800U, 1459200U, 1612800U, 1555200U, 1708800U },
        { 1440000U, 1939200U, 2246400U, 2572800U, 2400000U },
        { 2035200U, 2265600U, 3148800U, 3302400U, 3148800U },
    };
    static const ULONG caps[2][5] = {
        { 1017600U, 1478400U, 1651200U, 1651200U, 1785600U },
        { 1555200U, 1958400U, 2265600U, 2649600U, 2457600U },
    };
    for (unsigned d=0; d<5; d++) {
        ULONG f[3];
        for (unsigned p=0; p<3; p++) {
            e.thermal_profile=p;
            ULONG idx=compute_domain_max_idx(&e,d,100);
            assert(idx <= e.best_requestable[d]);
            f[p]=e.lut_khz[d][idx];
            if (p<2) {
                assert(f[p] <= caps[p][d]);
                assert(idx==e.best_requestable[d] || e.lut_khz[d][idx+1] > caps[p][d]);
            } else {
                assert(idx==e.best_requestable[d]);
            }
        }
        /* Strict monotonic Profile 0 < Profile 1 < Profile 2 across ALL clusters + L3. */
        assert(f[0] < f[1] && f[1] < f[2]);
        assert(f[0]==exp[0][d] && f[1]==exp[1][d] && f[2]==exp[2][d]);
    }

    /* Thermal cooling still clamps in uncapped Profile 2 and when stricter than caps. */
    e.thermal_profile=2; e.cluster_cool_st[3]=10;
    assert(compute_domain_max_idx(&e,3,100)==e.best_requestable[3]-10);
    e.thermal_profile=1; e.cluster_cool_st[3]=15;
    assert(compute_domain_max_idx(&e,3,100)==e.best_requestable[3]-15);
    e.cluster_cool_st[3]=0; e.cluster_cool_st[1]=99;
    assert(compute_domain_max_idx(&e,1,100)==0);
    e.cluster_cool_st[1]=0;

    /* User ceiling and explicit prime cap combine via min(). */
    e.thermal_profile=2;
    assert(compute_domain_max_idx(&e,3,50)==10);
    assert(compute_domain_max_idx(&e,3,100)==21);
    e.prime_cap_khz=1810000; /* snaps to 1804800 (idx 9) */
    assert(compute_domain_max_idx(&e,3,100)==9);
    e.thermal_profile=0; /* profile 0 cap (idx 7) stricter than prime cap */
    assert(compute_domain_max_idx(&e,3,100)==7);
    e.prime_cap_khz=600000; /* explicit lower cap wins */
    assert(compute_domain_max_idx(&e,3,100)==1);
    e.prime_cap_khz=0;

    /* L3 vote clamps to the profile L3 cap; Profile 2 releases to full L3. */
    e.thermal_profile=2; e.current_level[0]=0;
    for (unsigned d=1; d<5; d++) e.current_level[d]=e.best_requestable[d];
    vote_l3_from_clusters(&e);
    assert(e.current_level[0]==8 && e.lut_khz[0][8]==2035200);
    ULONG w=writes;
    e.thermal_profile=0;
    vote_l3_from_clusters(&e);
    assert(writes==w+1 && last_l3==2 && e.current_level[0]==2 && e.lut_khz[0][2]==844800);
    e.thermal_profile=1;
    vote_l3_from_clusters(&e);
    assert(writes==w+2 && last_l3==5 && e.current_level[0]==5 && e.lut_khz[0][5]==1440000);
    e.thermal_profile=2;
    vote_l3_from_clusters(&e);
    assert(writes==w+3 && last_l3==8 && e.current_level[0]==8);
}

static void test_display_off_all_domains_and_wake_release(void) {
    PERF_EXT e={0};
    for (unsigned i=0;i<5;i++) e.epss_va[i]=&e;
    load_profile_luts(&e);
    e.user_ceiling_pct=100;
    e.thermal_profile=2;
    for (unsigned d=0; d<5; d++) e.current_level[d]=e.best_requestable[d];

    /* DisplayOff==1: ALL 5 domains (L3 + 4 CPU clusters) strictly pinned to
     * their lowest safe idle OPP (index 0), regardless of profile/ceiling or
     * a stale wake-boost floor. */
    e.display_off=1;
    e.wake_boost_floor_pct=100;
    for (unsigned p=0; p<3; p++) {
        e.thermal_profile=p;
        for (unsigned d=0; d<5; d++) {
            assert(compute_domain_max_idx(&e,d,100)==0);
            assert(compute_domain_max_idx(&e,d,50)==0);
            assert(effective_ceiling_pct(&e,d)==PERF_OFF_CEIL_PCT);
        }
    }
    assert(perf_display_off_idle_lock(1)==1);
    assert(perf_display_off_idle_idx(3)==0);

    /* L3 vote clamps to index 0 as well while DisplayOff==1. */
    e.thermal_profile=2;
    unsigned prev_l3=l3_writes;
    vote_l3_from_clusters(&e);
    assert(l3_writes==prev_l3+1 && last_l3==0 && e.current_level[0]==0);
    /* Voting again is a no-op (already at floor). */
    vote_l3_from_clusters(&e);
    assert(l3_writes==prev_l3+1 && e.current_level[0]==0);

    /* DisplayOn: clamp released immediately; full wake boost (1.2 s window
     * starts at floor=100%) restores top requestable OPP immediately. */
    e.display_off=0;
    assert(perf_display_off_idle_lock(0)==0);
    e.wake_boost_floor_pct=100;
    for (unsigned d=0; d<5; d++) {
        assert(effective_ceiling_pct(&e,d)==100);
        assert(compute_domain_max_idx(&e,d,effective_ceiling_pct(&e,d))==e.best_requestable[d]);
    }
    /* Once boost ends, steady DC ceilings apply again; profile caps intact. */
    e.wake_boost_floor_pct=0;
    e.on_battery=1;
    e.power_saver=0;
    assert(effective_ceiling_pct(&e,4)==85 && effective_ceiling_pct(&e,3)==100);
    e.thermal_profile=0;
    assert(compute_domain_max_idx(&e,0,100)==2);
    assert(compute_domain_max_idx(&e,1,100)==12);
    assert(compute_domain_max_idx(&e,2,100)==9);
    assert(compute_domain_max_idx(&e,3,100)==7);
    assert(compute_domain_max_idx(&e,4,100)==10);
}

int main(void){
    test_table();
    PERF_EXT e={0}; e.epss_va[3]=&e; e.lut_count[3]=21;e.best_requestable[3]=20;
    e.lut_khz[3][0]=595200;e.lut_khz[3][19]=2956800;e.lut_khz[3][20]=3187200;
    e.user_ceiling_pct=100;e.cluster_temp_mc[3]=e.max_temp_mc=62000;
    e.thermal_profile=2; /* uncapped profile for top-vote retry replay */
    assert(compute_domain_max_idx(&e,3,100)==20);
    EPSS_OBSERVATION *o=&e.report.cpu[2];vote_epss_level(&e,3,20);assert(writes==1 && last==20);
    hw=20;mult=154;
    for(int i=0;i<40;i++)observe_epss(&e,3,20,100);
    assert(o->domain_khz==2956800 && o->readback_khz==3187200 && !o->retries && writes==1);
    mult=166;observe_epss(&e,3,20,100);assert(o->max_seen_khz==3187200 && o->max_request_samples==41);
    hw=19;mult=154;observe_epss(&e,3,20,100);assert(writes==1);
    hw=20;observe_epss(&e,3,20,100);hw=19;observe_epss(&e,3,20,100);assert(writes==1);
    for(int i=0;i<100;i++)observe_epss(&e,3,20,100);
    assert(writes==2 && o->retries==1 && last==20);
    vote_epss_level(&e,3,19);vote_epss_level(&e,3,20);
    for(int i=0;i<3;i++){
        e.prime_cap_khz=2956800;observe_epss(&e,3,20,100);
    }
    e.prime_cap_khz=0;
    #define BLOCK(field,v) do { e.field=v;for(int i=0;i<3;i++)observe_epss(&e,3,20,100);e.field=0; }while(0)
    BLOCK(thermal_zone,1);BLOCK(cluster_cool_st[3],1);BLOCK(max_temp_mc,100000);e.max_temp_mc=62000;
    BLOCK(user_ceiling_pct,99);e.user_ceiling_pct=100;
    for(int i=0;i<3;i++)observe_epss(&e,3,20,75);
    for(int i=0;i<3;i++)observe_epss(&e,3,19,100);
    hw=0xffffffffU;for(int i=0;i<3;i++)observe_epss(&e,3,20,100);assert(!o->readback_khz);
    mult=255;hw=19;for(int i=0;i<3;i++)observe_epss(&e,3,20,100);assert(!o->domain_khz);
    assert(writes==4);mult=154;unsigned r=reads;
    BLOCK(display_off,1);BLOCK(in_standby,1);BLOCK(stopping,1);
    r=reads;
    e.in_standby=1;vote_epss_level(&e,3,20);assert(writes==4 && reads==r);
    vote_epss_level(&e,3,0);assert(!last && writes==5 && e.vote_lock==0);
    e.in_standby=0;e.display_off=1;
    vote_epss_level(&e,3,20);assert(writes==6 && last==20);
    e.display_off=0;
    e.on_battery=1;
    assert(effective_ceiling_pct(&e,4)==85 && effective_ceiling_pct(&e,3)==100 && effective_trip_bias_mc(&e)==-5000);
    e.wake_boost_floor_pct=100;
    assert(effective_ceiling_pct(&e,4)==100 && effective_ceiling_pct(&e,3)==100);
    e.wake_boost_floor_pct=0;
    e.power_saver=1;assert(effective_ceiling_pct(&e,4)==70 && effective_ceiling_pct(&e,3)==70 && effective_trip_bias_mc(&e)==-8000);
    e.on_battery=0;e.power_saver=0;
    e.display_off=1;assert(effective_ceiling_pct(&e,4)==PERF_OFF_CEIL_PCT && effective_ceiling_pct(&e,3)==PERF_OFF_CEIL_PCT);
    e.wake_boost_floor_pct=100;assert(effective_ceiling_pct(&e,4)==PERF_OFF_CEIL_PCT);e.wake_boost_floor_pct=0;
    e.display_off=0;
    test_profile_retry(0,90000,0);
    test_profile_retry(1,95000,0);
    test_profile_retry(2,100000,1);
    test_profile_retry(UINT32_MAX,90000,0);
    test_profile_all_domain_caps();
    test_display_off_all_domains_and_wake_release();
    puts("PASS: profile retry guards at 90/95/100 C, invalid profile fallback, profile caps");
    puts("PASS: profile 0<1<2 caps across D0..D4, snapping, thermal clamp, prime min, L3 clamp");
    puts("PASS: peak, clamp, transient, single retry, caps, thermal, idle, invalid reads, park");
    puts("PASS: display-off 5-domain idle floor lock, display-on 1.2s wake boost release");
}
