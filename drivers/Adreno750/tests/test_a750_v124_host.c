/*
 * test_a750_v124_host.c - Host unit test suite (ASan + UBSan) for Adreno750
 * v1.2.3.0 / v1.2.4.0 DPU10 color/bringup, rotator NEON path, thermal/OPP/IFPC
 * helpers and SM8650 DP/DPU10 address-space isolation.
 *
 * Pure host C: compiles with:
 *   clang -fsanitize=address,undefined -Wall -Wextra -Werror \
 *         -I src tests/test_a750_v124_host.c src/a740_sched.c -o /tmp/test_a750_v124_host
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <ctype.h>

#include "disp_dpu10_color.h"
#include "disp_dpu10_bringup.h"
#include "disp_rotate.h"
#include "a740_sched.h"
#include "dp_hw_core.h"

static int g_checks;
static int g_fails;

static void check_cond(int ok, const char *file, int line, const char *expr)
{
    g_checks++;
    if (!ok) {
        g_fails++;
        fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
    }
}

#define CHECK(cond) check_cond((cond) ? 1 : 0, __FILE__, __LINE__, #cond)

#define CHECKF(cond, ...) do { \
    g_checks++; \
    if (!(cond)) { \
        g_fails++; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
    } \
} while (0)

#define CHECK_EQ_U32(got, want) do { \
    uint32_t g_ = (uint32_t)(got), w_ = (uint32_t)(want); \
    g_checks++; \
    if (g_ != w_) { \
        g_fails++; \
        fprintf(stderr, "FAIL %s:%d: %s = 0x%08x (%u), want 0x%08x (%u)\n", \
                __FILE__, __LINE__, #got, (unsigned)g_, (unsigned)g_, \
                (unsigned)w_, (unsigned)w_); \
    } \
} while (0)

#define CHECK_EQ_U64(got, want) do { \
    uint64_t g_ = (uint64_t)(got), w_ = (uint64_t)(want); \
    g_checks++; \
    if (g_ != w_) { \
        g_fails++; \
        fprintf(stderr, "FAIL %s:%d: %s = 0x%llx (%llu), want 0x%llx (%llu)\n", \
                __FILE__, __LINE__, #got, \
                (unsigned long long)g_, (unsigned long long)g_, \
                (unsigned long long)w_, (unsigned long long)w_); \
    } \
} while (0)

static void check_mem_eq(const void *a, const void *b, size_t n,
                         const char *file, int line, const char *what)
{
    g_checks++;
    if (memcmp(a, b, n) != 0) {
        g_fails++;
        const uint8_t *pa = (const uint8_t *)a;
        const uint8_t *pb = (const uint8_t *)b;
        size_t i = 0;
        while (i < n && pa[i] == pb[i]) i++;
        fprintf(stderr, "FAIL %s:%d: %s differs at byte %zu (got 0x%02x want 0x%02x)\n",
                file, line, what, i,
                i < n ? (unsigned)pa[i] : 0u,
                i < n ? (unsigned)pb[i] : 0u);
    }
}
#define CHECK_MEM_EQ(a, b, n) check_mem_eq((a), (b), (n), __FILE__, __LINE__, #a " == " #b)

/* ------------------------------------------------------------------------- */
/* Small source-file helpers for code-level verification of Windows-only hw.c */
/* ------------------------------------------------------------------------- */

static char *src_path_for(const char *name)
{
    const char *f = __FILE__;
    const char *slash = strrchr(f, '/');
    size_t len = (slash != NULL) ? (size_t)(slash - f + 1) : 0u;
    char *p = (char *)malloc(len + strlen("../src/") + strlen(name) + 8u);
    if (!p) exit(2);
    p[0] = '\0';
    if (slash != NULL) {
        memcpy(p, f, len);
        p[len] = '\0';
    } else {
        strcpy(p, "./");
    }
    strcat(p, "../src/");
    strcat(p, name);
    return p;
}

static char *load_text_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    long sz;
    char *buf;
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    sz = ftell(fp);
    if (sz < 0) { fclose(fp); return NULL; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }
    buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) { fclose(fp); exit(2); }
    if (sz > 0 && fread(buf, 1u, (size_t)sz, fp) != (size_t)sz) {
        fclose(fp);
        free(buf);
        return NULL;
    }
    buf[sz] = '\0';
    fclose(fp);
    return buf;
}

/* Remove C comments while preserving string/char literals. */
static char *strip_c_comments(const char *s)
{
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1u);
    size_t j = 0u;
    int in_str = 0, in_chr = 0;
    if (!out) exit(2);
    for (size_t i = 0u; i < n; ++i) {
        char c = s[i];
        if (in_str) {
            out[j++] = c;
            if (c == '\\' && i + 1u < n) out[j++] = s[++i];
            else if (c == '"') in_str = 0;
            continue;
        }
        if (in_chr) {
            out[j++] = c;
            if (c == '\\' && i + 1u < n) out[j++] = s[++i];
            else if (c == '\'') in_chr = 0;
            continue;
        }
        if (c == '"') { in_str = 1; out[j++] = c; continue; }
        if (c == '\'') { in_chr = 1; out[j++] = c; continue; }
        if (c == '/' && i + 1u < n && s[i + 1u] == '*') {
            i += 2u;
            while (i + 1u < n && !(s[i] == '*' && s[i + 1u] == '/')) i++;
            i++;
            continue;
        }
        if (c == '/' && i + 1u < n && s[i + 1u] == '/') {
            i += 2u;
            while (i < n && s[i] != '\n') i++;
            if (i < n) out[j++] = ' ';
            continue;
        }
        out[j++] = c;
    }
    out[j] = '\0';
    return out;
}

/* Remove ALL whitespace so formatting changes do not break substring checks. */
static char *compact_ws(const char *s)
{
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1u);
    size_t j = 0u;
    if (!out) exit(2);
    for (size_t i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
            c == '\f' || c == '\v') continue;
        out[j++] = (char)c;
    }
    out[j] = '\0';
    return out;
}

static void check_contains(const char *hay, const char *needle,
                           const char *file, int line, const char *what)
{
    g_checks++;
    if (hay == NULL || strstr(hay, needle) == NULL) {
        g_fails++;
        fprintf(stderr, "FAIL %s:%d: %s: missing '%s'\n", file, line, what, needle);
    }
}

static size_t parse_u64_array(const char *stripped, const char *name,
                              uint64_t *out, size_t max_n)
{
    const char *q = stripped;
    const char *p = NULL;
    while ((q = strstr(q, name)) != NULL) {
        const char *r = q + strlen(name);
        while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r') r++;
        if (*r == '[') {
            while (*r && *r != ']') r++;
            if (*r == ']') r++;
            while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r') r++;
        }
        if (*r == '=') {
            r++;
            while (*r == ' ' || *r == '\t' || *r == '\n' || *r == '\r') r++;
            if (*r == '{') {
                p = r + 1;
                break;
            }
        }
        q += strlen(name);
    }
    if (!p) return 0u;
    size_t n = 0u;
    while (*p && n < max_n) {
        char *end = NULL;
        uint64_t v;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',') p++;
        if (*p == '}') break;
        if (!(isdigit((unsigned char)*p))) break;
        v = strtoull(p, &end, 0);
        if (end == p) break;
        out[n++] = v;
        p = end;
        while (*p == 'U' || *p == 'u' || *p == 'L' || *p == 'l') p++;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == ',') p++;
    }
    return n;
}

/* Extract a normalized function body starting at signature and ending at its
 * matching closing brace ('{...}'). Returns 1 on success. */
static int extract_func_body(const char *norm, const char *sig,
                             char *out, size_t out_cap)
{
    const char *p = strstr(norm, sig);
    if (!p) return 0;
    const char *b = strchr(p, '{');
    if (!b) return 0;
    int depth = 0;
    const char *e = b;
    for (; *e; ++e) {
        if (*e == '{') depth++;
        else if (*e == '}') {
            depth--;
            if (depth == 0) { e++; break; }
        }
    }
    if (depth != 0) return 0;
    size_t len = (size_t)(e - b);
    if (len + 1u > out_cap) len = out_cap - 1u;
    memcpy(out, b, len);
    out[len] = '\0';
    return 1;
}

/* ------------------------------------------------------------------------- */
/* 1. disp_dpu10_color.h                                                     */
/* ------------------------------------------------------------------------- */

#define MOCK_COLOR_BYTES   0x60000u
#define MOCK_COLOR_WORDS   (MOCK_COLOR_BYTES / 4u)
#define MOCK_COLOR_LOG_MAX 8192u

typedef struct {
    uint32_t *mem;
    uint32_t writes;
    uint32_t reads;
    uint32_t barriers;
    uint32_t delays;
    uint64_t delay_us_total;
    uint32_t log_n;
    uint32_t log_off[MOCK_COLOR_LOG_MAX];
    uint32_t log_val[MOCK_COLOR_LOG_MAX];
    int oob;
    int stuck_flush;
    int flush_delay_reads;
    int force_gc_valid[4];
    uint32_t force_gc_val[4];
} MockColorIo;

static uint32_t mock_color_rd32(void *ctx, uint32_t off)
{
    MockColorIo *m = (MockColorIo *)ctx;
    m->reads++;
    if ((off & 3u) != 0u || off > MOCK_COLOR_BYTES - 4u) {
        m->oob = 1;
        return 0xFFFFFFFFu;
    }
    for (uint32_t i = 0u; i < A740_D10_DSPP_COUNT; ++i) {
        if (off == a740_d10_dspp_off(i) + A740_D10_DSPP_GC_OFF && m->force_gc_valid[i]) {
            return m->force_gc_val[i];
        }
    }
    uint32_t v = m->mem[off >> 2];
    if (off == A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF) {
        if (m->stuck_flush) {
            v |= A740_D10_CTL_FLUSH_DSPP;
            m->mem[off >> 2] = v;
            return v;
        }
        if ((v & A740_D10_CTL_FLUSH_DSPP) != 0u && m->flush_delay_reads > 0) {
            m->flush_delay_reads--;
            if (m->flush_delay_reads == 0) {
                m->mem[off >> 2] = v & ~A740_D10_CTL_FLUSH_DSPP;
            }
            return v;
        }
    }
    return v;
}

static void mock_color_wr32(void *ctx, uint32_t off, uint32_t val)
{
    MockColorIo *m = (MockColorIo *)ctx;
    if ((off & 3u) != 0u || off > MOCK_COLOR_BYTES - 4u) {
        m->oob = 1;
        return;
    }
    if (m->log_n < MOCK_COLOR_LOG_MAX) {
        m->log_off[m->log_n] = off;
        m->log_val[m->log_n] = val;
        m->log_n++;
    }
    m->writes++;
    if (off == A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF &&
        (val & A740_D10_CTL_FLUSH_DSPP) != 0u && !m->stuck_flush) {
        if (m->flush_delay_reads > 0) {
            m->mem[off >> 2] = val;
        } else {
            m->mem[off >> 2] = val & ~A740_D10_CTL_FLUSH_DSPP;
        }
    } else {
        m->mem[off >> 2] = val;
    }
}

static void mock_color_barrier(void *ctx)
{
    MockColorIo *m = (MockColorIo *)ctx;
    m->barriers++;
}

static void mock_color_delay_us(void *ctx, uint32_t us)
{
    MockColorIo *m = (MockColorIo *)ctx;
    m->delays++;
    m->delay_us_total += us;
}

static MockColorIo *mock_color_new(void)
{
    MockColorIo *m = (MockColorIo *)calloc(1u, sizeof(*m));
    if (!m) exit(2);
    m->mem = (uint32_t *)calloc(MOCK_COLOR_WORDS, sizeof(uint32_t));
    if (!m->mem) exit(2);
    return m;
}

static void mock_color_free(MockColorIo *m)
{
    if (!m) return;
    free(m->mem);
    free(m);
}

static void mock_color_reset_counts(MockColorIo *m)
{
    m->writes = 0u;
    m->reads = 0u;
    m->barriers = 0u;
    m->delays = 0u;
    m->delay_us_total = 0u;
    m->log_n = 0u;
}

static A740_DPU10_COLOR_IO mock_color_io(MockColorIo *m)
{
    A740_DPU10_COLOR_IO io;
    io.ctx = m;
    io.rd32 = mock_color_rd32;
    io.wr32 = mock_color_wr32;
    io.barrier = mock_color_barrier;
    io.delay_us = mock_color_delay_us;
    return io;
}

static uint32_t ref_gc_sample(const uint32_t *src, uint32_t i)
{
    uint64_t n = (uint64_t)i * 256u;
    uint32_t j = (uint32_t)(n / 1023u);
    uint32_t f = (uint32_t)(n % 1023u);
    uint64_t value = (uint64_t)src[j] * (uint64_t)(1023u - f);
    if (f != 0u) value += (uint64_t)src[j + 1u] * (uint64_t)f;
    return (uint32_t)((value + 32768u) / 65536u);
}

static uint32_t ref_gc_pair(const uint32_t (*gamma)[257], uint32_t channel, uint32_t pair)
{
    const uint32_t *src = gamma[(channel + 1u) % 3u];
    uint32_t lo = ref_gc_sample(src, pair * 2u);
    uint32_t hi = ref_gc_sample(src, pair * 2u + 1u);
    return lo | (hi << 16);
}

static void build_identity_gamma(uint32_t gamma[3][257])
{
    for (uint32_t c = 0u; c < 3u; ++c) {
        for (uint32_t i = 0u; i <= 255u; ++i) gamma[c][i] = i * 257u;
        gamma[c][256] = 65535u;
    }
}

static void build_night_gamma(uint32_t gamma[3][257])
{
    /* R=1.0 (65535), G=0.75 (49151), B=0.5 (32768) */
    for (uint32_t i = 0u; i <= 256u; ++i) {
        gamma[0][i] = 65535u;
        gamma[1][i] = 49151u;
        gamma[2][i] = 32768u;
    }
}

static void build_smooth_gamma(uint32_t gamma[3][257])
{
    static const uint32_t num[3] = { 3u, 2u, 1u };
    for (uint32_t c = 0u; c < 3u; ++c) {
        for (uint32_t i = 0u; i <= 255u; ++i) {
            uint32_t v = (uint32_t)(((uint64_t)i * 65535u * num[c]) / (255u * 3u));
            if (v > 65535u) v = 65535u;
            gamma[c][i] = v;
        }
        gamma[c][256] = gamma[c][255];
    }
}

static void test_color_offsets(void)
{
    CHECK_EQ_U32(A740_D10_DSPP_BASE, 0x54000u);
    CHECK_EQ_U32(A740_D10_DSPP_STRIDE, 0x2000u);
    CHECK_EQ_U32(A740_D10_DSPP_COUNT, 4u);
    CHECK_EQ_U32(A740_D10_DSPP_PCC_OFF, 0x1700u);
    CHECK_EQ_U32(A740_D10_DSPP_GC_OFF, 0x17c0u);
    CHECK_EQ_U32(A740_D10_DSPP_GC_OFF, A740_D10_DSPP_PCC_OFF + 0xc0u);
    CHECK_EQ_U32(A740_D10_DSPP_IGC_OFF, 0x1260u);
    CHECK_EQ_U32(A740_D10_DSPP_GAMUT_OFF, 0x1000u);
    CHECK_EQ_U32(A740_D10_CTL0_OFF, 0x15000u);
    CHECK_EQ_U32(A740_D10_CTL_FLUSH_OFF, 0x18u);
    CHECK_EQ_U32(A740_D10_CTL_DSPP_FLUSH0, 0x13cu);
    CHECK_EQ_U32(A740_D10_CTL_FLUSH_DSPP, 1u << 29);
    CHECK_EQ_U32(A740_D10_DSPP_FLUSH_GC, 1u << 5);
    CHECK_EQ_U32(A740_D10_DSPP_FLUSH_PCC, 1u << 4);

    /* MDSS_BASE 0x0AE00000 vs MDP_BASE 0x0AE01000: MDP offset = MDSS offset - 0x1000 */
    for (uint32_t i = 0u; i < 4u; ++i) {
        uint32_t mdp = a740_d10_dspp_off(i);
        CHECK_EQ_U32(mdp, 0x54000u + i * 0x2000u);
        CHECK_EQ_U32(mdp + 0x1000u, 0x55000u + i * 0x2000u); /* live FDT qcom,sde-dspp-off */
        CHECK_EQ_U32(mdp + A740_D10_DSPP_GC_OFF, 0x557c0u + i * 0x2000u);
        CHECK_EQ_U32(mdp + A740_D10_DSPP_GC_OFF + 0x1000u, 0x567c0u + i * 0x2000u);
    }
    CHECK_EQ_U32(A740_D10_CTL0_OFF + 0x1000u, 0x16000u);
    CHECK_EQ_U32(A740_D10_CTL0_OFF + A740_D10_CTL_DSPP_FLUSH0, 0x1513cu);
    CHECK_EQ_U32(A740_D10_CTL0_OFF + A740_D10_CTL_DSPP_FLUSH0 + 0x1000u, 0x1613cu);
    CHECK_EQ_U32(A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF + 0x1000u, 0x16018u);
}

static void test_color_gc_sample_and_pair(void)
{
    uint32_t gamma[3][257];
    build_identity_gamma(gamma);

    /* Identity ramp endpoints and monotonicity through the 1023-sample 10-bit LUT. */
    for (uint32_t c = 0u; c < 3u; ++c) {
        uint32_t prev = 0u;
        CHECK_EQ_U32(a740_d10_gc_sample(gamma[c], 0u), 0u);
        CHECK_EQ_U32(a740_d10_gc_sample(gamma[c], 1023u), 1023u);
        for (uint32_t i = 0u; i <= 1023u; ++i) {
            uint32_t got = a740_d10_gc_sample(gamma[c], i);
            uint32_t want = ref_gc_sample(gamma[c], i);
            CHECK_EQ_U32(got, want);
            CHECK(got <= 1023u);
            CHECK(got >= prev);
            prev = got;
        }
    }

    /* Identity packed pairs: sample(0)=0, sample(1)=1, ..., sample(1023)=1023. */
    CHECK_EQ_U32(a740_d10_gc_pair(gamma, 0u, 0u), 0x00010000u);
    for (uint32_t c = 0u; c < 3u; ++c) {
        for (uint32_t j = 0u; j < 512u; ++j) {
            CHECK_EQ_U32(a740_d10_gc_pair(gamma, c, j), ref_gc_pair(gamma, c, j));
        }
    }
    /* Smooth per-channel ramp: every FIFO word must match the reference sample/pair port. */
    build_smooth_gamma(gamma);
    for (uint32_t c = 0u; c < 3u; ++c) {
        for (uint32_t j = 0u; j < 512u; ++j) {
            uint32_t got = a740_d10_gc_pair(gamma, c, j);
            uint32_t want = ref_gc_pair(gamma, c, j);
            if (got != want) {
                fprintf(stderr, "FAIL %s:%d: gc_pair(c=%u,j=%u)=0x%08x want 0x%08x\n",
                        __FILE__, __LINE__, (unsigned)c, (unsigned)j,
                        (unsigned)got, (unsigned)want);
                g_fails++;
                g_checks++;
                break;
            }
            g_checks++;
        }
    }

    /* Warm night-light ramp: R=1.0, G=0.75, B=0.5 -> GC FIFO order is G, B, R. */
    uint32_t night[3][257];
    build_night_gamma(night);
    CHECK_EQ_U32(a740_d10_gc_sample(night[0], 0u), 1023u); /* R = 1.0 */
    CHECK_EQ_U32(a740_d10_gc_sample(night[1], 0u), 767u);  /* G = 0.75 (0.75*1023) */
    CHECK_EQ_U32(a740_d10_gc_sample(night[2], 0u), 512u);  /* B = 0.5  (0.5*1023) */
    CHECK_EQ_U32(a740_d10_gc_sample(night[0], 1023u), 1023u);
    CHECK_EQ_U32(a740_d10_gc_sample(night[1], 1023u), 767u);
    CHECK_EQ_U32(a740_d10_gc_sample(night[2], 1023u), 512u);
    CHECK_EQ_U32(a740_d10_gc_pair(night, 0u, 0u), 0x02ff02ffu); /* channel 0 = G */
    CHECK_EQ_U32(a740_d10_gc_pair(night, 1u, 0u), 0x02000200u); /* channel 1 = B */
    CHECK_EQ_U32(a740_d10_gc_pair(night, 2u, 0u), 0x03ff03ffu); /* channel 2 = R */
    for (uint32_t j = 0u; j < 512u; ++j) {
        CHECK_EQ_U32(a740_d10_gc_pair(night, 0u, j), 0x02ff02ffu);
        CHECK_EQ_U32(a740_d10_gc_pair(night, 1u, j), 0x02000200u);
        CHECK_EQ_U32(a740_d10_gc_pair(night, 2u, j), 0x03ff03ffu);
    }
}

static void verify_gc_log(const MockColorIo *m, const uint32_t (*gamma)[257],
                          uint32_t expect_extra, uint32_t expect_dsp_flush,
                          uint32_t expect_ctl_flush)
{
    size_t idx = 0u;
    for (uint32_t d = 0u; d < A740_D10_DSPP_COUNT; ++d) {
        uint32_t gc = a740_d10_dspp_off(d) + A740_D10_DSPP_GC_OFF;
        for (uint32_t c = 0u; c < 3u; ++c) {
            CHECK(idx < m->log_n && m->log_off[idx] == gc + 8u + c * 8u && m->log_val[idx] == 0u);
            idx++;
        }
        for (uint32_t j = 0u; j < 512u; ++j) {
            for (uint32_t c = 0u; c < 3u; ++c) {
                uint32_t want = ref_gc_pair(gamma, c, j);
                if (idx >= m->log_n || m->log_off[idx] != gc + 4u + c * 8u ||
                    m->log_val[idx] != want) {
                    fprintf(stderr, "FAIL %s:%d: DSPP%u pair j=%u c=%u log mismatch\n",
                            __FILE__, __LINE__, (unsigned)d, (unsigned)j, (unsigned)c);
                    g_fails++;
                    g_checks++;
                    return;
                }
                idx++;
                g_checks++;
            }
        }
        CHECK(idx < m->log_n && m->log_off[idx] == gc + 0x1cu && m->log_val[idx] == 1u);
        idx++;
        CHECK(idx < m->log_n && m->log_off[idx] == gc && m->log_val[idx] == 1u);
        idx++;
    }
    CHECK_EQ_U32((uint32_t)idx, expect_extra - (4u + 1u)); /* 6168 before flushes */
    for (uint32_t d = 0u; d < A740_D10_DSPP_COUNT; ++d) {
        CHECK(idx < m->log_n &&
              m->log_off[idx] == A740_D10_CTL0_OFF + A740_D10_CTL_DSPP_FLUSH0 + d * 4u &&
              m->log_val[idx] == expect_dsp_flush);
        idx++;
    }
    CHECK(idx < m->log_n &&
          m->log_off[idx] == A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF &&
          m->log_val[idx] == expect_ctl_flush);
    idx++;
    CHECK_EQ_U32((uint32_t)idx, expect_extra);
}

static void test_color_gc_apply_identity_and_nightlight(void)
{
    MockColorIo *m = mock_color_new();
    A740_DPU10_COLOR_IO io = mock_color_io(m);
    uint32_t orig[4] = { 0u, 0u, 0u, 0u };
    uint32_t gamma[3][257];

    /* capture of zeroed hardware -> all orig_gc = 0 */
    CHECK(a740_d10_gc_capture(&io, orig) == 1);
    CHECK_EQ_U32(orig[0], 0u); CHECK_EQ_U32(orig[1], 0u);
    CHECK_EQ_U32(orig[2], 0u); CHECK_EQ_U32(orig[3], 0u);

    /* Identity ramp: GC FIFO writes + flush + readback */
    build_identity_gamma(gamma);
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig, 1) == 1);
    CHECK(!m->oob);
    CHECK_EQ_U32(m->writes, 6169u); /* 4 * (3 zero + 1536 pairs + 2) + 4 DSPP flush + 1 CTL flush */
    CHECK_EQ_U32(m->barriers, 3u);
    CHECK_EQ_U32(m->delays, 0u);
    CHECK_EQ_U32(m->log_n, 6169u);
    verify_gc_log(m, (const uint32_t (*)[257])gamma, 6169u,
                  A740_D10_DSPP_FLUSH_GC, A740_D10_CTL_FLUSH_DSPP);
    for (uint32_t d = 0u; d < 4u; ++d) {
        uint32_t gc = a740_d10_dspp_off(d) + A740_D10_DSPP_GC_OFF;
        CHECK_EQ_U32(m->mem[(gc + 0u) >> 2], 1u);
        CHECK_EQ_U32(m->mem[(gc + 0x1cu) >> 2], 1u);
        CHECK_EQ_U32(m->mem[(gc + 8u) >> 2], 0u);
        CHECK_EQ_U32(m->mem[(gc + 0x10u) >> 2], 0u);
        CHECK_EQ_U32(m->mem[(gc + 0x18u) >> 2], 0u);
        CHECK_EQ_U32(m->mem[(A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF) >> 2], 0u);
    }

    /* Warm night-light ramp: verify exact FIFO channel ordering G, B, R. */
    build_night_gamma(gamma);
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig, 1) == 1);
    CHECK_EQ_U32(m->writes, 6169u);
    verify_gc_log(m, (const uint32_t (*)[257])gamma, 6169u,
                  A740_D10_DSPP_FLUSH_GC, A740_D10_CTL_FLUSH_DSPP);
    for (uint32_t d = 0u; d < 4u; ++d) {
        uint32_t gc = a740_d10_dspp_off(d) + A740_D10_DSPP_GC_OFF;
        CHECK_EQ_U32(m->mem[(gc + 4u) >> 2], 0x02ff02ffu);   /* G */
        CHECK_EQ_U32(m->mem[(gc + 0xcu) >> 2], 0x02000200u); /* B */
        CHECK_EQ_U32(m->mem[(gc + 0x14u) >> 2], 0x03ff03ffu);/* R */
    }

    /* Replay after warm wake: re-using saved boot orig_gc (zeros) must reapply full ramp. */
    build_smooth_gamma(gamma);
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig, 1) == 1);
    CHECK_EQ_U32(m->writes, 6169u);
    verify_gc_log(m, (const uint32_t (*)[257])gamma, 6169u,
                  A740_D10_DSPP_FLUSH_GC, A740_D10_CTL_FLUSH_DSPP);
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig, 1) == 1);
    CHECK_EQ_U32(m->writes, 6169u);
    verify_gc_log(m, (const uint32_t (*)[257])gamma, 6169u,
                  A740_D10_DSPP_FLUSH_GC, A740_D10_CTL_FLUSH_DSPP);

    mock_color_free(m);
}

static void test_color_readback_refusal_timeout_restore(void)
{
    MockColorIo *m = mock_color_new();
    A740_DPU10_COLOR_IO io = mock_color_io(m);
    uint32_t gamma[3][257];
    build_identity_gamma(gamma);

    /* Factory/QDCM GC already enabled on any slice -> refuse, zero writes. */
    for (uint32_t slice = 0u; slice < 4u; ++slice) {
        uint32_t orig[4] = { 0u, 0u, 0u, 0u };
        orig[slice] = 1u;
        mock_color_reset_counts(m);
        CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig, 1) == 0);
        CHECK_EQ_U32(m->writes, 0u);
        CHECK_EQ_U32(m->delays, 0u);
        CHECK_EQ_U32(m->barriers, 0u);
    }

    /* Wait-idle stuck flush: timeout after 275 * 200us = 55000us, no writes issued. */
    uint32_t orig0[4] = { 0u, 0u, 0u, 0u };
    m->stuck_flush = 1;
    mock_color_reset_counts(m);
    CHECK(a740_d10_color_wait_idle(&io, 55u) == 0);
    CHECK_EQ_U32(m->delays, 275u);
    CHECK_EQ_U64(m->delay_us_total, 55000ULL);
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig0, 1) == 0);
    CHECK_EQ_U32(m->writes, 0u);
    CHECK_EQ_U32(m->delays, 275u);
    m->stuck_flush = 0;
    memset(m->mem, 0, MOCK_COLOR_BYTES);

    /* Poll success after 3 delayed reads (3 * 200us = 600us). */
    mock_color_reset_counts(m);
    m->flush_delay_reads = 3;
    m->mem[(A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF) >> 2] = A740_D10_CTL_FLUSH_DSPP;
    CHECK(a740_d10_color_wait_idle(&io, 55u) == 1);
    CHECK_EQ_U32(m->delays, 3u);
    CHECK_EQ_U64(m->delay_us_total, 600ULL);
    m->flush_delay_reads = 0;
    memset(m->mem, 0, MOCK_COLOR_BYTES);

    /* Readback verification: force slice 2 GC_EN readback to 0 -> apply returns 0. */
    m->force_gc_valid[2] = 1;
    m->force_gc_val[2] = 0u;
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig0, 1) == 0);
    CHECK_EQ_U32(m->writes, 6169u);
    m->force_gc_val[2] = 2u; /* bit0 still 0 */
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, orig0, 1) == 0);
    m->force_gc_valid[2] = 0;

    /* Restore/bypass path (use_gc=0): writes orig_gc words only + flush. */
    uint32_t orig[4] = { 0x10u, 0x11u, 0x12u, 0x13u };
    memset(m->mem, 0, MOCK_COLOR_BYTES);
    for (uint32_t d = 0u; d < 4u; ++d) {
        uint32_t gc = a740_d10_dspp_off(d) + A740_D10_DSPP_GC_OFF;
        m->mem[gc >> 2] = orig[d];
        m->mem[(gc + 4u) >> 2] = 0xdeadbeefu; /* FIFO must stay untouched */
    }
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, NULL, orig, 0) == 1);
    CHECK_EQ_U32(m->writes, 9u);
    CHECK_EQ_U32(m->barriers, 3u);
    for (uint32_t d = 0u; d < 4u; ++d) {
        uint32_t gc = a740_d10_dspp_off(d) + A740_D10_DSPP_GC_OFF;
        CHECK_EQ_U32(m->log_off[d], gc);
        CHECK_EQ_U32(m->log_val[d], orig[d]);
        CHECK_EQ_U32(m->mem[gc >> 2], orig[d]);
        CHECK_EQ_U32(m->mem[(gc + 4u) >> 2], 0xdeadbeefu);
    }
    for (uint32_t d = 0u; d < 4u; ++d) {
        CHECK_EQ_U32(m->log_off[4u + d], A740_D10_CTL0_OFF + A740_D10_CTL_DSPP_FLUSH0 + d * 4u);
        CHECK_EQ_U32(m->log_val[4u + d], A740_D10_DSPP_FLUSH_GC);
    }
    CHECK_EQ_U32(m->log_off[8], A740_D10_CTL0_OFF + A740_D10_CTL_FLUSH_OFF);
    CHECK_EQ_U32(m->log_val[8], A740_D10_CTL_FLUSH_DSPP);

    /* Restore readback mismatch fails too. */
    m->force_gc_valid[3] = 1;
    m->force_gc_val[3] = 0u; /* want 1 (orig 0x13 & 1) */
    mock_color_reset_counts(m);
    CHECK(a740_d10_gc_apply(&io, NULL, orig, 0) == 0);
    m->force_gc_valid[3] = 0;

    /* Null/argument validation. */
    CHECK(a740_d10_gc_capture(NULL, orig) == 0);
    CHECK(a740_d10_gc_capture(&io, NULL) == 0);
    A740_DPU10_COLOR_IO bad = io;
    bad.rd32 = NULL;
    CHECK(a740_d10_gc_capture(&bad, orig) == 0);
    CHECK(a740_d10_color_wait_idle(NULL, 55u) == 0);
    bad = io; bad.delay_us = NULL;
    CHECK(a740_d10_color_wait_idle(&bad, 55u) == 0);
    bad = io; bad.wr32 = NULL;
    CHECK(a740_d10_gc_apply(&bad, (const uint32_t (*)[257])gamma, orig, 1) == 0);
    bad = io; bad.barrier = NULL;
    CHECK(a740_d10_gc_apply(&bad, (const uint32_t (*)[257])gamma, orig, 1) == 0);
    bad = io; bad.delay_us = NULL;
    CHECK(a740_d10_gc_apply(&bad, (const uint32_t (*)[257])gamma, orig, 1) == 0);
    CHECK(a740_d10_gc_apply(&io, (const uint32_t (*)[257])gamma, NULL, 1) == 0);
    CHECK(a740_d10_gc_apply(&io, NULL, orig, 1) == 0);
    CHECK(a740_d10_gc_apply(NULL, (const uint32_t (*)[257])gamma, orig, 1) == 0);

    mock_color_free(m);
}

/* ------------------------------------------------------------------------- */
/* 2. disp_dpu10_bringup.h                                                   */
/* ------------------------------------------------------------------------- */

#define MOCK_BR_BYTES   0x84000u
#define MOCK_BR_WORDS   (MOCK_BR_BYTES / 4u)
#define MOCK_BR_LOG_MAX 2048u

typedef struct {
    uint32_t *mem;
    uint32_t writes;
    uint32_t reads;
    uint32_t barriers;
    uint32_t log_n;
    uint32_t log_off[MOCK_BR_LOG_MAX];
    uint32_t log_val[MOCK_BR_LOG_MAX];
    int oob;
    int intf2_stuck_zero;
} MockBringupIo;

static uint32_t mock_br_rd32(void *ctx, uint32_t off)
{
    MockBringupIo *m = (MockBringupIo *)ctx;
    m->reads++;
    if ((off & 3u) != 0u || off > MOCK_BR_BYTES - 4u) {
        m->oob = 1;
        return 0xFFFFFFFFu;
    }
    if (m->intf2_stuck_zero && off == A740_D10_INTF2 + 0x00u) return 0u;
    return m->mem[off >> 2];
}

static void mock_br_wr32(void *ctx, uint32_t off, uint32_t val)
{
    MockBringupIo *m = (MockBringupIo *)ctx;
    if ((off & 3u) != 0u || off > MOCK_BR_BYTES - 4u) {
        m->oob = 1;
        return;
    }
    if (m->log_n < MOCK_BR_LOG_MAX) {
        m->log_off[m->log_n] = off;
        m->log_val[m->log_n] = val;
        m->log_n++;
    }
    m->writes++;
    m->mem[off >> 2] = val;
    if (m->intf2_stuck_zero && off == A740_D10_INTF2 + 0x00u) {
        m->mem[off >> 2] = 0u;
    }
}

static void mock_br_barrier(void *ctx)
{
    MockBringupIo *m = (MockBringupIo *)ctx;
    m->barriers++;
}

static MockBringupIo *mock_br_new(void)
{
    MockBringupIo *m = (MockBringupIo *)calloc(1u, sizeof(*m));
    if (!m) exit(2);
    m->mem = (uint32_t *)calloc(MOCK_BR_WORDS, sizeof(uint32_t));
    if (!m->mem) exit(2);
    return m;
}

static void mock_br_free(MockBringupIo *m)
{
    if (!m) return;
    free(m->mem);
    free(m);
}

static void mock_br_reset_counts(MockBringupIo *m)
{
    m->writes = 0u;
    m->reads = 0u;
    m->barriers = 0u;
    m->log_n = 0u;
}

static A740_DPU10_COLOR_IO mock_br_io(MockBringupIo *m)
{
    A740_DPU10_COLOR_IO io;
    io.ctx = m;
    io.rd32 = mock_br_rd32;
    io.wr32 = mock_br_wr32;
    io.barrier = mock_br_barrier;
    io.delay_us = NULL;
    return io;
}

typedef struct {
    uint32_t base;
    uint32_t size;
} AddrRange;

/* Target 0 DPU10 blocks in MDP-relative bytes (g_MdpVa = 0x0AE01000), including
 * the TOP global block (0x0..0x3ff) used by a740_d10_bringup_core(). */
static const AddrRange kTarget0Ranges[] = {
    { 0x00000u, 0x00400u }, /* TOP global */
    { 0x15000u, 0x01000u }, /* CTL0 */
    { 0x35000u, 0x01000u }, /* INTF1 */
    { 0x36000u, 0x01000u }, /* INTF2 */
    { 0x4000u, 0x02000u }, { 0x6000u, 0x02000u },
    { 0x8000u, 0x02000u }, { 0xa000u, 0x02000u }, /* VIG0..3 */
    { 0x44000u, 0x01000u }, { 0x45000u, 0x01000u },
    { 0x46000u, 0x01000u }, { 0x47000u, 0x01000u }, /* LM0..3 */
    { 0x4e000u, 0x01000u }, { 0x4f000u, 0x01000u }, /* MERGE_3D_0/1 */
    { 0x69000u, 0x01000u }, { 0x6a000u, 0x01000u },
    { 0x6b000u, 0x01000u }, { 0x6c000u, 0x01000u }, /* PP0..3 */
    { 0x80000u, 0x02000u } /* DSC common/cores/wrappers 0..3 */
};
#define TARGET0_RANGE_COUNT (sizeof(kTarget0Ranges) / sizeof(kTarget0Ranges[0]))

static int range_contains(const AddrRange *r, uint32_t off, uint32_t size)
{
    uint64_t end = (uint64_t)r->base + (uint64_t)r->size;
    uint64_t wend = (uint64_t)off + (uint64_t)size;
    return off >= r->base && wend <= end;
}

static int is_target0_addr(uint32_t off)
{
    for (size_t i = 0u; i < TARGET0_RANGE_COUNT; ++i) {
        if (range_contains(&kTarget0Ranges[i], off, 4u)) return 1;
    }
    return 0;
}

static uint32_t br_reg(const MockBringupIo *m, uint32_t off)
{
    return m->mem[off >> 2];
}

static void check_all_writes_target0(const MockBringupIo *m, const char *label)
{
    uint32_t bad = 0u;
    g_checks++;
    for (uint32_t i = 0u; i < m->log_n; ++i) {
        if (!is_target0_addr(m->log_off[i])) {
            if (bad < 4u) {
                fprintf(stderr, "FAIL %s:%d: %s write %u to non-Target0 offset 0x%05x\n",
                        __FILE__, __LINE__, label, (unsigned)i,
                        (unsigned)m->log_off[i]);
            }
            bad++;
        }
    }
    if (bad != 0u) g_fails++;
}

static const uint8_t kRefPps132[132] = {
    0x80, 0x00, 0x0a, 0xc0, 0x12, 0x00, 0x00, 0x89,
    0x30, 0x80, 0x08, 0x48, 0x05, 0xdc, 0x00, 0x14,
    0x02, 0xee, 0x02, 0xee, 0x02, 0x00, 0x02, 0x97,
    0x00, 0x20, 0x02, 0x1e, 0x00, 0x0a, 0x00, 0x0d,
    0x05, 0x7a, 0x03, 0xaa, 0x18, 0x00, 0x10, 0xf0,
    0x03, 0x0c, 0x20, 0x00, 0x06, 0x0b, 0x0b, 0x33,
    0x0e, 0x1c, 0x2a, 0x38, 0x46, 0x54, 0x62, 0x69,
    0x70, 0x77, 0x79, 0x7b, 0x7d, 0x7e, 0x01, 0x02,
    0x01, 0x00, 0x09, 0x40, 0x09, 0xbe, 0x19, 0xfc,
    0x19, 0xfa, 0x19, 0xf8, 0x1a, 0x38, 0x1a, 0x78,
    0x1a, 0xb6, 0x2a, 0xb6, 0x2a, 0xf4, 0x2a, 0xf4,
    0x4b, 0x34, 0x63, 0x74, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
};

static const uint32_t kRefDscFields[27] = {
    0x20120258u, 0x084805dcu, 0x001402eeu, 0x000002eeu,
    0x02970200u, 0x00000020u, 0x000a021eu, 0x0000000du,
    0x03aa057au, 0x10f01800u, 0x00000000u, 0x00000983u,
    0x00002000u, 0x03316b06u, 0x382a1c0eu, 0x69625446u,
    0x7b797770u, 0x00007e7du, 0x00308400u, 0x00318c63u,
    0x00c494a5u, 0x00731484u, 0x00a4a0e7u, 0x00d62d6au,
    0x3cf80002u, 0x36e38e3au, 0x34d34d36u
};

static void build_dsc_lanes(A740_D10_DSC_LANE lanes[4])
{
    for (uint32_t i = 0u; i < 4u; ++i) {
        int ok = a740_d10_dsc_compute(i, &lanes[i]);
        CHECK(ok == 1);
    }
}

static void test_bringup_offsets(void)
{
    CHECK_EQ_U32(A740_D10_VIG_BASE, 0x04000u);
    CHECK_EQ_U32(A740_D10_VIG_STRIDE, 0x2000u);
    CHECK_EQ_U32(A740_D10_LM_BASE, 0x44000u);
    CHECK_EQ_U32(A740_D10_LM_STRIDE, 0x1000u);
    CHECK_EQ_U32(A740_D10_PP_BASE, 0x69000u);
    CHECK_EQ_U32(A740_D10_PP_STRIDE, 0x1000u);
    CHECK_EQ_U32(A740_D10_MERGE3D0, 0x4e000u);
    CHECK_EQ_U32(A740_D10_MERGE3D1, 0x4f000u);
    CHECK_EQ_U32(A740_D10_DSC_CMN0, 0x80000u);
    CHECK_EQ_U32(A740_D10_DSC_STRIDE, 0x1000u);
    CHECK_EQ_U32(A740_D10_INTF1, 0x35000u);
    CHECK_EQ_U32(A740_D10_INTF2, 0x36000u);
    CHECK_EQ_U32(A740_D10_CTL0, 0x15000u);
    CHECK_EQ_U32(A740_D10_TOP_INTR_EN, 0x0010u);
    CHECK_EQ_U32(A740_D10_TOP_INTR_CLEAR, 0x0018u);
    CHECK_EQ_U32(A740_D10_TOP_SPARE, 0x0028u);
    CHECK_EQ_U32(A740_D10_TOP_SPLIT_EN, 0x02f4u);
    CHECK_EQ_U32(A740_D10_TOP_SPLIT_UP, 0x02f8u);
    CHECK_EQ_U32(A740_D10_TOP_SPLIT_LOW, 0x03f0u);
    CHECK_EQ_U32(A740_D10_CTL_INTF_FLUSH, 0x110u);
    CHECK_EQ_U32(A740_D10_CTL_DSC_FLUSH, 0x104u);
    CHECK_EQ_U32(A740_D10_CTL_FETCH_VIG, 0x000f0000u);
    CHECK_EQ_U32(A740_D10_SLICE_SZ, 0x084802eeu);
    CHECK_EQ_U32(A740_D10_SLICE_SZ, (2120u << 16) | 750u);
    CHECK_EQ_U32(A740_D10_DSC_DATAFLOW, 0x12bc1202u);

    static const uint32_t exp_vig[4] = { 0x4000u, 0x6000u, 0x8000u, 0xa000u };
    static const uint32_t exp_lm[4] = { 0x44000u, 0x45000u, 0x46000u, 0x47000u };
    static const uint32_t exp_pp[4] = { 0x69000u, 0x6a000u, 0x6b000u, 0x6c000u };
    static const uint32_t exp_dsc_cmn[4] = { 0x80000u, 0x80000u, 0x81000u, 0x81000u };
    static const uint32_t exp_dsc_core[4] = { 0x80100u, 0x80200u, 0x81100u, 0x81200u };
    static const uint32_t exp_dsc_ctl[4] = { 0x80f00u, 0x80f80u, 0x81f00u, 0x81f80u };
    for (uint32_t i = 0u; i < 4u; ++i) {
        CHECK_EQ_U32(a740_d10_vig_off(i), exp_vig[i]);
        CHECK_EQ_U32(a740_d10_lm_off(i), exp_lm[i]);
        CHECK_EQ_U32(a740_d10_pp_off(i), exp_pp[i]);
        CHECK_EQ_U32(a740_d10_dsc_cmn_off(i), exp_dsc_cmn[i]);
        CHECK_EQ_U32(a740_d10_dsc_core_off(i), exp_dsc_core[i]);
        CHECK_EQ_U32(a740_d10_dsc_ctl_off(i), exp_dsc_ctl[i]);
    }
    /* All Target 0 blocks fit inside MDP_SIZE 0x83000 from g_MdpVa. */
    for (size_t i = 0u; i < TARGET0_RANGE_COUNT; ++i) {
        uint64_t end = (uint64_t)kTarget0Ranges[i].base + kTarget0Ranges[i].size;
        CHECK(end <= 0x83000ULL);
    }
}

static void test_bringup_timing(void)
{
    A740_D10_TIMING t;
    memset(&t, 0, sizeof(t));
    CHECK(a740_d10_timing_for_hz(0u, &t) == 0);
    CHECK(a740_d10_timing_for_hz(60u, NULL) == 0);

    static const uint32_t hz[4] = { 60u, 90u, 120u, 144u };
    static const uint32_t hbp[4] = { 100u, 100u, 100u, 38u };
    static const uint32_t hfp[4] = { 118u, 118u, 118u, 57u };
    static const uint32_t vfp[4] = { 2382u, 811u, 26u, 26u };
    static const uint32_t tline[4] = { 738u, 738u, 738u, 615u };
    static const uint32_t tlines[4] = { 4712u, 3141u, 2356u, 2356u };
    for (size_t i = 0u; i < 4u; ++i) {
        memset(&t, 0, sizeof(t));
        CHECK(a740_d10_timing_for_hz(hz[i], &t) == 1);
        CHECK_EQ_U32(t.width, 3000u);
        CHECK_EQ_U32(t.height, 2120u);
        CHECK_EQ_U32(t.hpw, 20u);
        CHECK_EQ_U32(t.hbp, hbp[i]);
        CHECK_EQ_U32(t.hfp, hfp[i]);
        CHECK_EQ_U32(t.vpw, 2u);
        CHECK_EQ_U32(t.vbp, 208u);
        CHECK_EQ_U32(t.vfp, vfp[i]);
        CHECK_EQ_U32(a740_d10_t_line(&t), tline[i]);
        CHECK_EQ_U32(a740_d10_t_lines(&t), tlines[i]);
        CHECK_EQ_U32(500u + t.hpw + t.hbp + t.hfp, tline[i]);
        CHECK_EQ_U32(t.height + t.vpw + t.vbp + t.vfp, tlines[i]);
    }
    static const uint32_t bad_hz[] = { 1u, 30u, 59u, 61u, 89u, 91u, 119u, 121u,
                                       143u, 145u, 240u, 0xffffffffu };
    for (size_t i = 0u; i < sizeof(bad_hz) / sizeof(bad_hz[0]); ++i) {
        CHECK(a740_d10_timing_for_hz(bad_hz[i], &t) == 0);
    }
}

static void test_bringup_dsc_compute_and_pps(void)
{
    A740_D10_DSC_LANE lanes[4];
    memset(lanes, 0, sizeof(lanes));
    for (uint32_t i = 0u; i < 4u; ++i) {
        CHECK(a740_d10_dsc_compute(i, &lanes[i]) == 1);
        CHECK_EQ_U32(lanes[i].cmn_main, 0x83u);
        CHECK_EQ_U32(lanes[i].data_flow, A740_D10_DSC_DATAFLOW);
        CHECK_EQ_U32(lanes[i].mux, i);
        CHECK_EQ_U32(lanes[i].config, 0x3801u);
        CHECK_EQ_U32(lanes[i].swap, 0x0002c688u);
        CHECK_EQ_U32(lanes[i].merge, 0u);
        CHECK_EQ_U32(lanes[i].alignment, 0u);
        for (uint32_t k = 0u; k < 27u; ++k) {
            CHECK_EQ_U32(lanes[i].fields[k], kRefDscFields[k]);
        }
    }
    CHECK(a740_d10_dsc_compute(4u, &lanes[0]) == 0);
    CHECK(a740_d10_dsc_compute(0xffffffffu, &lanes[0]) == 0);
    CHECK(a740_d10_dsc_compute(0u, NULL) == 0);

    CHECK_EQ_U32(sizeof(A740_D10_DSC_PACKET), 132u);
    CHECK_EQ_U32(offsetof(A740_D10_DSC_PACKET, pps), 4u);

    A740_D10_DSC_PACKET pkt;
    for (uint32_t i = 0u; i < 4u; ++i) {
        memset(&pkt, 0x5a, sizeof(pkt));
        CHECK(a740_d10_dsc_make_pps(&lanes[i], &pkt) == 1);
        CHECK_EQ_U32(pkt.header, 0xc00a0080u);
        CHECK_MEM_EQ((const uint8_t *)&pkt, kRefPps132, sizeof(kRefPps132));
    }

    /* Byte-for-byte identity across all 4 lanes. */
    A740_D10_DSC_PACKET pkt0, pkti;
    CHECK(a740_d10_dsc_make_pps(&lanes[0], &pkt0) == 1);
    for (uint32_t i = 1u; i < 4u; ++i) {
        CHECK(a740_d10_dsc_make_pps(&lanes[i], &pkti) == 1);
        CHECK_MEM_EQ((const uint8_t *)&pkti, (const uint8_t *)&pkt0, 132u);
    }

    /* Null validation. NOTE: calling a740_d10_dsc_make_pps(NULL, &pkt) would
     * dereference NULL before the null check in current source (bug at
     * src/disp_dpu10_bringup.h:266-267 vs guard at :270), so verify statically
     * instead of tripping UBSan here and aborting the rest of the suite. */
    CHECK(a740_d10_dsc_make_pps(&lanes[0], NULL) == 0);
    {
        char *hpath = src_path_for("disp_dpu10_bringup.h");
        char *hraw = load_text_file(hpath);
        CHECK(hraw != NULL);
        if (hraw != NULL) {
            const char *fn = strstr(hraw, "static inline int a740_d10_dsc_make_pps(");
            const char *open = fn ? strchr(fn, '{') : NULL;
            const char *guard = open ? strstr(open, "if (s == 0 || pkt == 0)") : NULL;
            const char *deref = open ? strstr(open, "s->fields[0]") : NULL;
            int deref_before_guard = (deref != NULL && (guard == NULL || deref < guard));
            CHECKF(!deref_before_guard,
                   "src/disp_dpu10_bringup.h:266-267 dereferences s->fields[0..1] "
                   "before null check 'if (s == 0 || pkt == 0)' at line 270");
            free(hraw);
        }
        free(hpath);
    }

    /* Negative validation cases: each mutated lane must be rejected. */
    A740_D10_DSC_LANE bad;
    bad = lanes[0]; bad.config &= ~1u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.data_flow = 0u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[0] = (bad.fields[0] & 0x0fffffffu) | 0x10000000u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[0] = (bad.fields[0] & ~15u) | 7u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[0] &= ~(1u << 4);
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[0] |= (1u << 21);
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[0] = (bad.fields[0] & ~(1023u << 10)) | (127u << 10);
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[1] = (bad.fields[1] & 0xffffu) | (2121u << 16);
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[1] = (bad.fields[1] & 0xffff0000u) | 1499u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[2] = 0x001402efu;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[3] = 749u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[4] = 0u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[12] = 8191u;
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[14] = 0u; /* non-increasing thresholds */
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
    bad = lanes[0]; bad.fields[18] = (bad.fields[18] & ~31u) | 31u; /* minQp>maxQp */
    CHECK(a740_d10_dsc_make_pps(&bad, &pkt) == 0);
}

static void test_bringup_dsc_program(void)
{
    A740_D10_DSC_LANE lanes[4];
    build_dsc_lanes(lanes);
    MockBringupIo *m = mock_br_new();
    A740_DPU10_COLOR_IO io = mock_br_io(m);

    static const uint32_t exp_cmn[4] = { 0x80000u, 0u, 0x81000u, 0u };
    static const uint32_t exp_core[4] = { 0x80100u, 0x80200u, 0x81100u, 0x81200u };
    static const uint32_t exp_ctl[4] = { 0x80f00u, 0x80f80u, 0x81f00u, 0x81f80u };

    for (uint32_t i = 0u; i < 4u; ++i) {
        mock_br_reset_counts(m);
        a740_d10_dsc_program(&io, i, &lanes[i]);
        uint32_t exp_writes = (i % 2u == 0u) ? 34u : 33u;
        CHECK_EQ_U32(m->writes, exp_writes);
        CHECK_EQ_U32(m->log_n, exp_writes);
        uint32_t k = 0u;
        if (i % 2u == 0u) {
            CHECK_EQ_U32(m->log_off[k], exp_cmn[i]);
            CHECK_EQ_U32(m->log_val[k], lanes[i].cmn_main);
            k++;
        }
        CHECK_EQ_U32(m->log_off[k], exp_core[i]);
        CHECK_EQ_U32(m->log_val[k], lanes[i].data_flow);
        k++;
        for (uint32_t f = 0u; f < 27u; ++f) {
            CHECK_EQ_U32(m->log_off[k], exp_core[i] + 0x30u + 4u * f);
            CHECK_EQ_U32(m->log_val[k], lanes[i].fields[f]);
            k++;
        }
        CHECK_EQ_U32(m->log_off[k], exp_ctl[i]);
        CHECK_EQ_U32(m->log_val[k], lanes[i].mux);
        k++;
        CHECK_EQ_U32(m->log_off[k], exp_ctl[i] + 8u);
        CHECK_EQ_U32(m->log_val[k], lanes[i].swap);
        k++;
        CHECK_EQ_U32(m->log_off[k], exp_ctl[i] + 0x14u);
        CHECK_EQ_U32(m->log_val[k], lanes[i].alignment);
        k++;
        CHECK_EQ_U32(m->log_off[k], exp_ctl[i] + 0x10u);
        CHECK_EQ_U32(m->log_val[k], lanes[i].merge);
        k++;
        CHECK_EQ_U32(m->log_off[k], exp_ctl[i] + 4u);
        CHECK_EQ_U32(m->log_val[k], lanes[i].config);
        k++;
        CHECK_EQ_U32(k, exp_writes);
    }
    mock_br_free(m);
}

static void run_bringup_core(MockBringupIo *m, const A740_D10_TIMING *mtime,
                             const A740_D10_DSC_LANE lanes[4],
                             uint32_t splash_pa, uint32_t fmt, uint32_t pat,
                             const uint32_t *vig_op, const uint32_t *vig_fetch)
{
    A740_DPU10_COLOR_IO io = mock_br_io(m);
    a740_d10_bringup_core(&io, mtime, lanes, splash_pa, fmt, pat, vig_op, vig_fetch);
}

static void test_bringup_core_and_enable(void)
{
    A740_D10_TIMING mtime;
    A740_D10_DSC_LANE lanes[4];
    build_dsc_lanes(lanes);
    CHECK(a740_d10_timing_for_hz(144u, &mtime) == 1);

    MockBringupIo *m = mock_br_new();
    A740_DPU10_COLOR_IO io = mock_br_io(m);
    uint32_t zero4[4] = { 0u, 0u, 0u, 0u };
    const uint32_t splash = 0x11223344u;
    const uint32_t fmt = 0x0a0b0c0du;
    const uint32_t pat = 0x01020304u;

    run_bringup_core(m, &mtime, lanes, splash, fmt, pat, zero4, zero4);
    CHECK(!m->oob);
    CHECK_EQ_U32(m->writes, 449u);
    CHECK_EQ_U32(m->log_n, 449u);
    CHECK_EQ_U32(m->barriers, 1u);
    check_all_writes_target0(m, "bringup_core");

    /* TOP */
    CHECK_EQ_U32(br_reg(m, A740_D10_TOP_INTR_EN), 0u);
    CHECK_EQ_U32(br_reg(m, A740_D10_TOP_INTR_CLEAR), 0xffffffffu);
    CHECK_EQ_U32(br_reg(m, A740_D10_TOP_SPARE), 0u);
    CHECK_EQ_U32(br_reg(m, A740_D10_TOP_SPLIT_UP), 0u);
    CHECK_EQ_U32(br_reg(m, A740_D10_TOP_SPLIT_LOW), 0u);
    CHECK_EQ_U32(br_reg(m, A740_D10_TOP_SPLIT_EN), 1u);

    /* LM0..3 + PP0..3 */
    CHECK_EQ_U32(A740_D10_SLICE_SZ, (mtime.height << 16) | (mtime.width / 4u));
    for (uint32_t i = 0u; i < 4u; ++i) {
        uint32_t lm = a740_d10_lm_off(i);
        uint32_t pp = a740_d10_pp_off(i);
        CHECK_EQ_U32(br_reg(m, lm + 0x00u), (i & 1u) ? 0x80000000u : 0u);
        CHECK_EQ_U32(br_reg(m, lm + 0x04u), A740_D10_SLICE_SZ);
        CHECK_EQ_U32(br_reg(m, lm + 0x08u), 0u);
        CHECK_EQ_U32(br_reg(m, lm + 0x10u), 0u);
        for (uint32_t st = 0u; st < 11u; ++st) {
            uint32_t off = lm + 0x20u + st * 0x18u;
            CHECK_EQ_U32(br_reg(m, off + 4u), 0x00ff0000u);
            CHECK_EQ_U32(br_reg(m, off), st >= 4u ? 0x600u : 0x400u);
        }
        CHECK_EQ_U32(br_reg(m, pp + 0x00u), 0u);
        CHECK_EQ_U32(br_reg(m, pp + 0x0cu), 0u);
        CHECK_EQ_U32(br_reg(m, pp + 0xd0u), 0u);
        CHECK_EQ_U32(br_reg(m, pp + 0xe0u), 1u);
    }
    for (uint32_t b = A740_D10_MERGE3D0; b <= A740_D10_MERGE3D1; b += 0x1000u) {
        CHECK_EQ_U32(br_reg(m, b), 0u);
        CHECK_EQ_U32(br_reg(m, b + 4u), 0u);
    }

    /* DSC lanes programmed */
    for (uint32_t i = 0u; i < 4u; ++i) {
        CHECK_EQ_U32(br_reg(m, a740_d10_dsc_core_off(i)), lanes[i].data_flow);
        CHECK_EQ_U32(br_reg(m, a740_d10_dsc_ctl_off(i)), lanes[i].mux);
        CHECK_EQ_U32(br_reg(m, a740_d10_dsc_ctl_off(i) + 4u), lanes[i].config);
        CHECK_EQ_U32(br_reg(m, a740_d10_dsc_ctl_off(i) + 8u), lanes[i].swap);
    }

    /* VIG0..3 */
    for (uint32_t i = 0u; i < 4u; ++i) {
        uint32_t p = a740_d10_vig_off(i);
        CHECK_EQ_U32(br_reg(m, p + 0x00u), A740_D10_SLICE_SZ);
        CHECK_EQ_U32(br_reg(m, p + 0x08u), i * 750u);
        CHECK_EQ_U32(br_reg(m, p + 0x0cu), A740_D10_SLICE_SZ);
        CHECK_EQ_U32(br_reg(m, p + 0x10u), (i & 1u) ? 750u : 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x14u), splash);
        CHECK_EQ_U32(br_reg(m, p + 0x18u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x1cu), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x20u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x24u), 12000u);
        CHECK_EQ_U32(br_reg(m, p + 0x28u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x30u), fmt);
        CHECK_EQ_U32(br_reg(m, p + 0x34u), pat);
        CHECK_EQ_U32(br_reg(m, p + 0x38u), 0x80000000u);
        CHECK_EQ_U32(br_reg(m, p + 0x44u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x48u), 0x87u);
        CHECK_EQ_U32(br_reg(m, p + 0x100u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x104u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x108u), A740_D10_SLICE_SZ);
        CHECK_EQ_U32(br_reg(m, p + 0x110u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x114u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x118u), A740_D10_SLICE_SZ);
        CHECK_EQ_U32(br_reg(m, p + 0x120u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x124u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x128u), A740_D10_SLICE_SZ);
        CHECK_EQ_U32(br_reg(m, p + 0x330u), 4u);
        CHECK_EQ_U32(br_reg(m, p + 0xa04u), 0u);
        CHECK_EQ_U32(br_reg(m, p + 0x1a00u), 0u);
    }

    /* INTF1/2 timing values (disabled) */
    uint32_t line = a740_d10_t_line(&mtime);
    uint32_t lines = a740_d10_t_lines(&mtime);
    uint32_t first = mtime.hpw + mtime.hbp;
    uint32_t vstart = mtime.vpw + mtime.vbp;
    uint32_t vend = vstart + mtime.height;
    for (uint32_t i = 0u; i < 2u; ++i) {
        uint32_t itf = (i == 0u) ? A740_D10_INTF1 : A740_D10_INTF2;
        CHECK_EQ_U32(br_reg(m, itf + 0x00u), 0u);
        CHECK_EQ_U32(br_reg(m, itf + 0x04u), 0x80800000u);
        CHECK_EQ_U32(br_reg(m, itf + 0x08u), (line << 16) | mtime.hpw);
        CHECK_EQ_U32(br_reg(m, itf + 0x0cu), line * lines);
        CHECK_EQ_U32(br_reg(m, itf + 0x10u), 0u);
        CHECK_EQ_U32(br_reg(m, itf + 0x14u), line * mtime.vpw);
        CHECK_EQ_U32(br_reg(m, itf + 0x18u), 0u);
        CHECK_EQ_U32(br_reg(m, itf + 0x1cu), line * vstart);
        CHECK_EQ_U32(br_reg(m, itf + 0x20u), 0u);
        CHECK_EQ_U32(br_reg(m, itf + 0x24u), line * vend - 1u);
        CHECK_EQ_U32(br_reg(m, itf + 0x3cu), ((first + 499u) << 16) | first);
        CHECK_EQ_U32(br_reg(m, itf + 0x40u), 0u);
        CHECK_EQ_U32(br_reg(m, itf + 0x60u), 0x1111u);
        CHECK_EQ_U32(br_reg(m, itf + 0x64u), ((first + 249u) << 16) | first);
        CHECK_EQ_U32(br_reg(m, itf + 0x68u), 0u);
        CHECK_EQ_U32(br_reg(m, itf + 0x8cu), 0x11u);
        CHECK_EQ_U32(br_reg(m, itf + 0x90u), 0x2100u);
        CHECK_EQ_U32(br_reg(m, itf + 0xa8u), 3u);
        CHECK_EQ_U32(br_reg(m, itf + 0x170u), (lines - 24u) * line + 1u);
        CHECK_EQ_U32(br_reg(m, itf + 0x25cu), (i == 0u) ? 0x000f0000u : 0x000f0002u);
        CHECK_EQ_U32(br_reg(m, itf + 0x294u), 0u);
    }

    /* CTL0 topology & flush; CTL_START must never be written. */
    uint32_t ctl = A740_D10_CTL0;
    CHECK_EQ_U32(br_reg(m, ctl + 0x14u), 0xf0000000u);
    CHECK_EQ_U32(br_reg(m, ctl + 0xe0u), 1u);
    CHECK_EQ_U32(br_reg(m, ctl + 0xe4u), 0u);
    CHECK_EQ_U32(br_reg(m, ctl + 0xe8u), 0xfu);
    CHECK_EQ_U32(br_reg(m, ctl + 0xecu), 0u);
    CHECK_EQ_U32(br_reg(m, ctl + 0xf0u), 0u);
    CHECK_EQ_U32(br_reg(m, ctl + 0xf4u), 6u);
    CHECK_EQ_U32(br_reg(m, ctl + 0xf8u), 0u);
    CHECK_EQ_U32(br_reg(m, ctl + 0xfcu), 0x000f0000u);
    CHECK_EQ_U32(br_reg(m, ctl + 0x134u), 2u);
    CHECK_EQ_U32(br_reg(m, ctl + 0x138u), 0u);
    CHECK_EQ_U32(br_reg(m, ctl + 0x00u), 0x0100002du);
    CHECK_EQ_U32(br_reg(m, ctl + 0x04u), 0x0100002du);
    CHECK_EQ_U32(br_reg(m, ctl + 0x08u), 0x15000140u);
    CHECK_EQ_U32(br_reg(m, ctl + 0x0cu), 0x15000140u);
    for (uint32_t i = 0u; i < 4u; ++i) {
        CHECK_EQ_U32(br_reg(m, ctl + 0x40u + i * 4u), 0u);
        CHECK_EQ_U32(br_reg(m, ctl + 0x70u + i * 4u), 0u);
        CHECK_EQ_U32(br_reg(m, ctl + 0xa0u + i * 4u), 0u);
        CHECK_EQ_U32(br_reg(m, ctl + 0xb8u + i * 4u), 0u);
    }
    CHECK_EQ_U32(br_reg(m, ctl + 0x100u), 0u);
    CHECK_EQ_U32(br_reg(m, ctl + A740_D10_CTL_DSC_FLUSH), 0xfu);
    CHECK_EQ_U32(br_reg(m, ctl + A740_D10_CTL_INTF_FLUSH), 6u);
    CHECK_EQ_U32(br_reg(m, ctl + 0x18u),
                 (1u << 31) | (1u << 22) | (1u << 18) | (1u << 17) | 0x3c7u);
    uint32_t start_writes = 0u;
    for (uint32_t i = 0u; i < m->log_n; ++i) {
        if (m->log_off[i] == ctl + 0x1cu) start_writes++;
    }
    CHECK_EQ_U32(start_writes, 0u);

    /* bringup_core deliberately leaves INTF1/2 EN=0 until enable_intf(), so
     * detect_lost must report lost=1 here, while all other live fields match. */
    A740_D10_HEALTH h;
    mock_br_reset_counts(m);
    int lost = a740_d10_detect_lost(&io, &h);
    CHECK_EQ_U32((uint32_t)lost, 1u);
    CHECK_EQ_U32((uint32_t)h.lost, 1u);
    CHECK_EQ_U32(h.ctl_intf_active, 6u);
    CHECK_EQ_U32(h.ctl_fetch, 0x000f0000u);
    CHECK_EQ_U32(h.ctl_dsc, 0xfu);
    CHECK_EQ_U32(h.ctl_intf_master, 2u);
    CHECK_EQ_U32(h.intf1_en, 0u);
    CHECK_EQ_U32(h.intf2_en, 0u);
    CHECK_EQ_U32(h.intf1_htotal, 615u);
    CHECK_EQ_U32(h.intf2_htotal, 615u);
    CHECK_EQ_U32(h.intf1_vtotal, 2356u);
    CHECK_EQ_U32(h.intf2_vtotal, 2356u);
    CHECK_EQ_U32(h.intf1_mux, 0x000f0000u);
    CHECK_EQ_U32(h.intf2_mux, 0x000f0002u);
    for (uint32_t i = 0u; i < 4u; ++i) {
        CHECK_EQ_U32(h.vig_sz[i], A740_D10_SLICE_SZ);
        CHECK_EQ_U32(h.vig_fmt[i], fmt);
        CHECK_EQ_U32(h.lm_sz[i], A740_D10_SLICE_SZ);
        CHECK_EQ_U32(h.lm_op[i], (i & 1u) ? 0x80000000u : 0u);
    }
    CHECK_EQ_U32(h.dsc0_flow, A740_D10_DSC_DATAFLOW);
    CHECK_EQ_U32(h.dsc3_flow, A740_D10_DSC_DATAFLOW);
    /* v1.2.5.3: A740_D10_TOP_SPLIT_EN reads back 0 on live SM8650 OPD2404 hardware. */
    (void)h.split_en;
    CHECK_EQ_U32(m->reads, 31u); /* 12 CTL/INTF + 16 VIG/LM + 2 DSC + 1 split */
    CHECK_EQ_U32(m->writes, 0u);

    /* enable_intf: cold -> 6 writes, both INTF EN=1, returns 1. */
    mock_br_reset_counts(m);
    CHECK(a740_d10_enable_intf(&io) == 1);
    CHECK_EQ_U32(m->writes, 6u);
    CHECK_EQ_U32(m->barriers, 3u);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF1 + 0x00u), 1u);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF2 + 0x00u), 1u);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF1 + 0x8cu), 0x11u);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF1 + 0xa8u), 3u);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF2 + 0x8cu), 0x11u);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF2 + 0xa8u), 3u);
    /* Check master started before slave in the write log. */
    uint32_t first_i1_en = UINT32_MAX, first_i2_en = UINT32_MAX;
    for (uint32_t i = 0u; i < m->log_n; ++i) {
        if (m->log_off[i] == A740_D10_INTF1 + 0x00u && first_i1_en == UINT32_MAX)
            first_i1_en = i;
        if (m->log_off[i] == A740_D10_INTF2 + 0x00u && first_i2_en == UINT32_MAX)
            first_i2_en = i;
    }
    CHECK(first_i1_en < first_i2_en);

    /* With both INTF enabled the live pipeline is healthy: detect returns 0. */
    mock_br_reset_counts(m);
    CHECK_EQ_U32((uint32_t)a740_d10_detect_lost(&io, &h), 0u);
    CHECK_EQ_U32((uint32_t)h.lost, 0u);
    CHECK_EQ_U32(h.intf1_en, 1u);
    CHECK_EQ_U32(h.intf2_en, 1u);
    CHECK_EQ_U32(m->writes, 0u);

    /* enable_intf: already-live INTF2 is not rewritten -> 5 writes, 2 barriers. */
    mock_br_reset_counts(m);
    CHECK(a740_d10_enable_intf(&io) == 1);
    CHECK_EQ_U32(m->writes, 5u);
    CHECK_EQ_U32(m->barriers, 2u);
    uint32_t i2_writes = 0u;
    for (uint32_t i = 0u; i < m->log_n; ++i) {
        if (m->log_off[i] == A740_D10_INTF2 + 0x00u) i2_writes++;
    }
    CHECK_EQ_U32(i2_writes, 0u);

    /* INTF2 stuck zero: returns 0. */
    m->intf2_stuck_zero = 1;
    mock_br_reset_counts(m);
    CHECK(a740_d10_enable_intf(&io) == 0);
    m->intf2_stuck_zero = 0;

    /* Recover INTF2 (its last write was swallowed by stuck-zero), then healthy. */
    mock_br_reset_counts(m);
    CHECK(a740_d10_enable_intf(&io) == 1);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF1 + 0x00u), 1u);
    CHECK_EQ_U32(br_reg(m, A740_D10_INTF2 + 0x00u), 1u);
    CHECK_EQ_U32((uint32_t)a740_d10_detect_lost(&io, &h), 0u);
    CHECK_EQ_U32(h.intf1_en, 1u);
    CHECK_EQ_U32(h.intf2_en, 1u);

    /* Null/argument validation. */
    CHECK(a740_d10_enable_intf(NULL) == 0);
    A740_DPU10_COLOR_IO badio = io;
    badio.wr32 = NULL;
    CHECK(a740_d10_enable_intf(&badio) == 0);
    badio = io; badio.rd32 = NULL;
    CHECK(a740_d10_enable_intf(&badio) == 0);
    CHECK(a740_d10_detect_lost(NULL, &h) == 1);
    badio = io; badio.rd32 = NULL;
    CHECK(a740_d10_detect_lost(&badio, &h) == 1);
    CHECK(a740_d10_detect_lost(&io, NULL) == 1);

    mock_br_reset_counts(m);
    a740_d10_bringup_core(NULL, &mtime, lanes, splash, fmt, pat, zero4, zero4);
    badio = io; badio.wr32 = NULL;
    a740_d10_bringup_core(&badio, &mtime, lanes, splash, fmt, pat, zero4, zero4);
    a740_d10_bringup_core(&io, NULL, lanes, splash, fmt, pat, zero4, zero4);
    a740_d10_bringup_core(&io, &mtime, NULL, splash, fmt, pat, zero4, zero4);
    CHECK_EQ_U32(m->writes, 0u);

    mock_br_free(m);
}

static void test_bringup_timings_and_custom_vig(void)
{
    static const uint32_t hz[4] = { 60u, 90u, 120u, 144u };
    static const uint32_t htot[4] = { 738u, 738u, 738u, 615u };
    static const uint32_t vtot[4] = { 4712u, 3141u, 2356u, 2356u };
    A740_D10_DSC_LANE lanes[4];
    build_dsc_lanes(lanes);
    for (size_t k = 0u; k < 4u; ++k) {
        MockBringupIo *m = mock_br_new();
        A740_DPU10_COLOR_IO io = mock_br_io(m);
        A740_D10_TIMING t;
        CHECK(a740_d10_timing_for_hz(hz[k], &t) == 1);
        uint32_t vigop[4] = { 0u, 0x00000005u, 0u, 0x80000003u };
        uint32_t vigfc[4] = { 0u, 0x85u, 0u, 0x86u };
        if (k == 1u) {
            run_bringup_core(m, &t, lanes, 0x55aa0011u, 0x12345678u, 0x87654321u, vigop, vigfc);
        } else {
            uint32_t zero4[4] = { 0u, 0u, 0u, 0u };
            run_bringup_core(m, &t, lanes, 0x55aa0011u, 0x12345678u, 0x87654321u, zero4, zero4);
        }
        CHECK_EQ_U32(m->writes, 449u);
        CHECK(a740_d10_enable_intf(&io) == 1);
        A740_D10_HEALTH h;
        CHECK(a740_d10_detect_lost(&io, &h) == 0);
        CHECK_EQ_U32(h.intf1_htotal, htot[k]);
        CHECK_EQ_U32(h.intf2_htotal, htot[k]);
        CHECK_EQ_U32(h.intf1_vtotal, vtot[k]);
        CHECK_EQ_U32(h.intf2_vtotal, vtot[k]);
        if (k == 1u) {
            for (uint32_t i = 0u; i < 4u; ++i) {
                uint32_t p = a740_d10_vig_off(i);
                uint32_t op = vigop[i] ? vigop[i] : 0x80000000u;
                uint32_t fc = vigfc[i] ? vigfc[i] : 0x87u;
                CHECK_EQ_U32(br_reg(m, p + 0x38u), op | 0x80000000u);
                CHECK_EQ_U32(br_reg(m, p + 0x48u), fc);
            }
        }
        mock_br_free(m);
    }
}

static void run_recovery_case(const MockBringupIo *healthy, const A740_D10_TIMING *mtime,
                              const A740_D10_DSC_LANE lanes[4],
                              uint32_t off, uint32_t bad_val, const char *label)
{
    MockBringupIo *m = mock_br_new();
    memcpy(m->mem, healthy->mem, MOCK_BR_BYTES);
    m->mem[off >> 2] = bad_val;
    A740_DPU10_COLOR_IO io = mock_br_io(m);
    A740_D10_HEALTH h;
    int lost = a740_d10_detect_lost(&io, &h);
    CHECKF(lost == 1, "recovery case '%s': detect_lost should detect corruption at 0x%x", label, (unsigned)off);
    if (lost != 0) {
        run_bringup_core(m, mtime, lanes, 0x22110000u, 0x12345678u, 0x87654321u, NULL, NULL);
        mock_br_reset_counts(m);
        int en = a740_d10_enable_intf(&io);
        CHECKF(en == 1, "recovery case '%s': enable_intf failed", label);
        CHECKF(m->writes == 6u, "recovery case '%s': enable walks=%u want 6", label, (unsigned)m->writes);
        int lost2 = a740_d10_detect_lost(&io, &h);
        CHECKF(lost2 == 0, "recovery case '%s': still lost after recovery (ret=%d)", label, lost);
    }
    mock_br_free(m);
}

static void test_bringup_warm_vs_cold_recovery(void)
{
    A740_D10_TIMING mtime;
    A740_D10_DSC_LANE lanes[4];
    build_dsc_lanes(lanes);
    CHECK(a740_d10_timing_for_hz(144u, &mtime) == 1);

    MockBringupIo *healthy = mock_br_new();
    A740_DPU10_COLOR_IO hio = mock_br_io(healthy);
    uint32_t zero4[4] = { 0u, 0u, 0u, 0u };
    run_bringup_core(healthy, &mtime, lanes, 0x22110000u, 0x12345678u, 0x87654321u, zero4, zero4);
    CHECK(a740_d10_enable_intf(&hio) == 1);
    CHECK(a740_d10_detect_lost(&hio, NULL) == 1); /* null out */
    A740_D10_HEALTH h;
    CHECK(a740_d10_detect_lost(&hio, &h) == 0);

    /* Warm wake: dispatch leaves hardware untouched (0 writes, no mem change). */
    mock_br_reset_counts(healthy);
    uint32_t *snap = (uint32_t *)malloc(MOCK_BR_BYTES);
    if (!snap) exit(2);
    memcpy(snap, healthy->mem, MOCK_BR_BYTES);
    int lost = a740_d10_detect_lost(&hio, &h);
    if (lost != 0) {
        run_bringup_core(healthy, &mtime, lanes, 0u, 0u, 0u, zero4, zero4);
        (void)a740_d10_enable_intf(&hio);
    }
    CHECK_EQ_U32(healthy->writes, 0u);
    CHECK_EQ_U32(healthy->barriers, 0u);
    CHECK(memcmp(snap, healthy->mem, MOCK_BR_BYTES) == 0);

    /* Cold-wake: corrupt each health field -> detect==1 -> full recovery -> healthy. */
    /* CTL0 fields */
    run_recovery_case(healthy, &mtime, lanes, A740_D10_CTL0 + 0xf4u, 0u, "ctl_intf_active");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_CTL0 + 0xfcu, 0u, "ctl_fetch");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_CTL0 + 0xe8u, 0u, "ctl_dsc");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_CTL0 + 0x134u, 0u, "ctl_intf_master");
    /* INTF1/2 enable, hsync/vsync timing, mux */
    run_recovery_case(healthy, &mtime, lanes, A740_D10_INTF1 + 0x00u, 0u, "intf1_en");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_INTF2 + 0x00u, 0u, "intf2_en");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_INTF1 + 0x08u,
                      (738u << 16) | 20u, "intf1_htotal");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_INTF2 + 0x08u,
                      (738u << 16) | 20u, "intf2_htotal_mismatch");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_INTF1 + 0x0cu, 0u, "intf1_vtotal");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_INTF1 + 0x25cu, 0u, "intf1_mux");
    run_recovery_case(healthy, &mtime, lanes, A740_D10_INTF2 + 0x25cu, 0x000f0000u, "intf2_mux");
    /* TOP split */
    /* v1.2.5.3: split_en==0 is normal on OPD2404; test ctl_intf_master loss instead. */
    run_recovery_case(healthy, &mtime, lanes, A740_D10_CTL0 + 0x134u, 0u, "ctl_intf_master");
    /* DSC */
    run_recovery_case(healthy, &mtime, lanes, a740_d10_dsc_core_off(0u), 0u, "dsc0_flow");
    run_recovery_case(healthy, &mtime, lanes, a740_d10_dsc_core_off(3u), 0u, "dsc3_flow");
    /* VIG/LM */
    run_recovery_case(healthy, &mtime, lanes, a740_d10_vig_off(2u) + 0x00u, 0u, "vig2_sz");
    run_recovery_case(healthy, &mtime, lanes, a740_d10_vig_off(1u) + 0x30u, 0u, "vig1_fmt");
    run_recovery_case(healthy, &mtime, lanes, a740_d10_lm_off(3u) + 0x04u, 0u, "lm3_sz");
    run_recovery_case(healthy, &mtime, lanes, a740_d10_lm_off(1u) + 0x00u, 0u, "lm1_op_odd");
    run_recovery_case(healthy, &mtime, lanes, a740_d10_lm_off(0u) + 0x00u, 0x80000000u, "lm0_op_even");

    /* Cold wake from all-zero state: full bringup 449 + enable 6 writes. */
    MockBringupIo *cold = mock_br_new();
    A740_DPU10_COLOR_IO cio = mock_br_io(cold);
    CHECK(a740_d10_detect_lost(&cio, &h) == 1);
    run_bringup_core(cold, &mtime, lanes, 0x22110000u, 0x12345678u, 0x87654321u, zero4, zero4);
    CHECK_EQ_U32(cold->writes, 449u);
    CHECK_EQ_U32(cold->barriers, 1u);
    mock_br_reset_counts(cold);
    CHECK(a740_d10_enable_intf(&cio) == 1);
    CHECK_EQ_U32(cold->writes, 6u);
    CHECK_EQ_U32(cold->barriers, 3u);
    CHECK(a740_d10_detect_lost(&cio, &h) == 0);
    check_all_writes_target0(cold, "cold_bringup");

    free(snap);
    mock_br_free(healthy);
    mock_br_free(cold);
}

static void test_bringup_comment_contract_bug(void)
{
    char *p = src_path_for("disp_dpu10_bringup.h");
    char *raw = load_text_file(p);
    CHECK(raw != NULL);
    if (raw != NULL) {
        /* Actual contract (and all callers): return 1 = LOST (run bringup),
         * return 0 = intact (warm wake, leave hardware untouched). The comment
         * block at src/disp_dpu10_bringup.h:349-351 states the inverse. */
        int comment_inverted =
            (strstr(raw, "Returns 1 if the CTL0/LM/VIG/INTF/DSC live pipeline is intact") != NULL);
        CHECKF(!comment_inverted,
               "src/disp_dpu10_bringup.h:350-351 comment says return 1=intact/0=lost, "
               "but implementation returns 1=lost/0=intact");
        free(raw);
    }
    free(p);
}

/* ------------------------------------------------------------------------- */
/* 3. disp_rotate.h (scalar reference vs ARM64 NEON rot_fast path)           */
/* ------------------------------------------------------------------------- */

static uint32_t ref_map_pixel(uint32_t px_val, int is_rgba, int lut_active,
                              const uint32_t *lut_r, const uint32_t *lut_g,
                              const uint32_t *lut_b)
{
    if (is_rgba) {
        if (!lut_active) {
            return (px_val & 0xFF00FF00u) | ((px_val & 0x00FF0000u) >> 16) |
                   ((px_val & 0x000000FFu) << 16);
        }
        return (px_val & 0xFF000000u) | lut_r[px_val & 0xFFu] |
               lut_g[(px_val >> 8) & 0xFFu] | lut_b[(px_val >> 16) & 0xFFu];
    }
    if (!lut_active) return px_val;
    return (px_val & 0xFF000000u) | lut_r[(px_val >> 16) & 0xFFu] |
           lut_g[(px_val >> 8) & 0xFFu] | lut_b[px_val & 0xFFu];
}

static A740_VIEWPORT ref_viewport(uint32_t sw, uint32_t sh, uint32_t pw,
                                  uint32_t ph, uint32_t rot, uint32_t stretch_fill)
{
    A740_VIEWPORT v = { 0u, 0u, pw, ph };
    if (!sw || !sh || !pw || !ph) {
        v.w = 0u; v.h = 0u;
        return v;
    }
    if (stretch_fill) return v;
    if (rot == A740_ROT_90 || rot == A740_ROT_270) {
        uint32_t t = sw; sw = sh; sh = t;
    }
    uint64_t w = (uint64_t)sw * ph;
    uint64_t h = (uint64_t)sh * pw;
    if (w > h) {
        uint64_t fit = ((h + sw) / sw) & ~1ULL;
        if (fit < ph) v.h = fit ? (uint32_t)fit : (ph >= 2u ? 2u : 1u);
    } else if (h > w) {
        uint64_t fit = ((w + sh) / sh) & ~1ULL;
        if (fit < pw) v.w = fit ? (uint32_t)fit : (pw >= 2u ? 2u : 1u);
    }
    v.x = ((pw - v.w) / 2u) & ~1u;
    v.y = ((ph - v.h) / 2u) & ~1u;
    return v;
}

static void ref_blit(uint32_t rot, const uint8_t *src, uint32_t src_w,
                     uint32_t src_h, uint32_t src_pitch, uint32_t *out,
                     uint32_t fb_w, uint32_t fb_h, int is_rgba, int lut_active,
                     const uint32_t *lut_r, const uint32_t *lut_g,
                     const uint32_t *lut_b, uint32_t stretch_fill)
{
    A740_VIEWPORT v = ref_viewport(src_w, src_h, fb_w, fb_h, rot, stretch_fill);
    int swap = (rot == A740_ROT_90 || rot == A740_ROT_270);
    uint32_t rw = swap ? src_h : src_w;
    uint32_t rh = swap ? src_w : src_h;
    for (uint32_t py = 0u; py < fb_h; ++py) {
        uint32_t y = py - v.y;
        uint32_t ys = (y < v.h) ? (uint32_t)((uint64_t)y * rh / v.h) : rh;
        for (uint32_t px = 0u; px < fb_w; ++px) {
            uint32_t x = px - v.x;
            uint32_t u = (x < v.w) ? (uint32_t)((uint64_t)x * rw / v.w) : rw;
            if (u == rw || ys == rh) {
                out[(size_t)py * fb_w + px] = 0u;
                continue;
            }
            uint32_t sx = swap ? ys : u;
            uint32_t sy = swap ? u : ys;
            if (rot == A740_ROT_90 || rot == A740_ROT_180) sx = src_w - 1u - sx;
            if (rot == A740_ROT_270 || rot == A740_ROT_180) sy = src_h - 1u - sy;
            uint32_t pxv = ((const uint32_t *)(src + (size_t)sy * src_pitch))[sx];
            out[(size_t)py * fb_w + px] = ref_map_pixel(pxv, is_rgba, lut_active,
                                                        lut_r, lut_g, lut_b);
        }
    }
}

static uint32_t test_src_pixel(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t a = 0x80u + ((x * 7u + y * 3u + seed) & 0x7fu);
    uint32_t r = (x * 13u + y * 29u + seed * 5u) & 0xffu;
    uint32_t g = (x * 3u + y * 17u + seed * 11u) & 0xffu;
    uint32_t b = (x * 31u + y * 5u + seed * 3u) & 0xffu;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void fill_src_test(uint8_t *src, uint32_t src_w, uint32_t src_h,
                          uint32_t src_pitch, uint32_t seed)
{
    memset(src, 0xCD, (size_t)src_pitch * src_h);
    for (uint32_t y = 0u; y < src_h; ++y) {
        uint32_t *row = (uint32_t *)(src + (size_t)y * src_pitch);
        for (uint32_t x = 0u; x < src_w; ++x) {
            row[x] = test_src_pixel(x, y, seed);
        }
    }
}

static void fill_test_luts(uint32_t lut_r[256], uint32_t lut_g[256], uint32_t lut_b[256])
{
    for (uint32_t i = 0u; i < 256u; ++i) {
        lut_r[i] = (i * 7u + 11u) & 0xffu;
        lut_g[i] = (255u - i) & 0xffu;
        lut_b[i] = (i * 3u + 29u) & 0xffu;
    }
}

static void test_rotate_map_pixel_and_neon_helpers(void)
{
#if defined(A740_ROT_NEON)
    CHECK_EQ_U32(A740_ROT_NEON, 1u);
#else
    CHECKF(0, "A740_ROT_NEON not enabled on this host");
#endif
    uint32_t lut_r[256], lut_g[256], lut_b[256];
    fill_test_luts(lut_r, lut_g, lut_b);
    static const uint32_t vals[] = {
        0x00000000u, 0xffffffffu, 0x11223344u, 0x89abcdefu, 0x0000ff00u,
        0x00ff0000u, 0xff0000ffu, 0x12345678u
    };
    for (size_t i = 0u; i < sizeof(vals) / sizeof(vals[0]); ++i) {
        uint32_t v = vals[i];
        uint32_t bgra_swapped = (v & 0xFF00FF00u) | ((v & 0x00FF0000u) >> 16) |
                                ((v & 0xFFu) << 16);
        CHECK_EQ_U32(a740_rot_map_pixel(v, 0, 0, NULL, NULL, NULL), v);
        CHECK_EQ_U32(a740_rot_map_pixel(v, 1, 0, NULL, NULL, NULL), bgra_swapped);
        uint32_t rgba_lut = (v & 0xFF000000u) | lut_r[v & 0xffu] |
                            lut_g[(v >> 8) & 0xffu] | lut_b[(v >> 16) & 0xffu];
        uint32_t bgra_lut = (v & 0xFF000000u) | lut_r[(v >> 16) & 0xffu] |
                            lut_g[(v >> 8) & 0xffu] | lut_b[v & 0xffu];
        CHECK_EQ_U32(a740_rot_map_pixel(v, 1, 1, lut_r, lut_g, lut_b), rgba_lut);
        CHECK_EQ_U32(a740_rot_map_pixel(v, 0, 1, lut_r, lut_g, lut_b), bgra_lut);
    }

#if defined(A740_ROT_NEON)
    uint32_t in4[4] = { 0x11223344u, 0x55667788u, 0x99aabbccu, 0xddeeff00u };
    uint32_t out4[4] = { 0u, 0u, 0u, 0u };
    a740_v4u32 v = a740_neon_load4(in4);
    a740_neon_store4(out4, v);
    CHECK_MEM_EQ(in4, out4, sizeof(in4));
    a740_v4u32 sw = a740_neon_swap_rb(v);
    uint32_t sw_out[4];
    a740_neon_store4(sw_out, sw);
    for (uint32_t i = 0u; i < 4u; ++i) {
        CHECK_EQ_U32(sw_out[i], ref_map_pixel(in4[i], 1, 0, NULL, NULL, NULL));
    }
#endif
}

static uint32_t padding_bad_bytes(const uint8_t *buf, uint32_t pitch,
                                  uint32_t width_px, uint32_t height_px, uint8_t sentinel)
{
    uint32_t bad = 0u;
    size_t start = (size_t)width_px * 4u;
    if ((size_t)pitch <= start) return 0u;
    for (uint32_t y = 0u; y < height_px; ++y) {
        const uint8_t *row = buf + (size_t)y * pitch;
        for (size_t i = start; i < (size_t)pitch; ++i) {
            if (row[i] != sentinel) bad++;
        }
    }
    return bad;
}

static uint32_t pixels_bad(const uint8_t *dst, uint32_t dst_pitch,
                           const uint32_t *ref, uint32_t fb_w, uint32_t fb_h,
                           uint32_t *first_px, uint32_t *first_py,
                           uint32_t *first_got, uint32_t *first_want)
{
    uint32_t bad = 0u;
    int recorded = 0;
    for (uint32_t py = 0u; py < fb_h; ++py) {
        const uint32_t *row = (const uint32_t *)(dst + (size_t)py * dst_pitch);
        for (uint32_t px = 0u; px < fb_w; ++px) {
            uint32_t got = row[px];
            uint32_t want = ref[(size_t)py * fb_w + px];
            if (got != want) {
                if (!recorded) {
                    recorded = 1;
                    *first_px = px; *first_py = py;
                    *first_got = got; *first_want = want;
                }
                bad++;
            }
        }
    }
    return bad;
}

static void run_rot_case(uint32_t rot, uint32_t src_w, uint32_t src_h,
                         uint32_t fb_w, uint32_t fb_h, int is_rgba,
                         int lut_active, uint32_t stretch_fill, uint32_t pad,
                         uint32_t seed, const char *label)
{
    uint32_t sw = src_w + pad;
    uint32_t fw = fb_w + pad;
    uint32_t src_pitch = sw * 4u;
    uint32_t fb_pitch = fw * 4u;
    size_t src_sz = (size_t)src_pitch * src_h;
    size_t fb_sz = (size_t)fb_pitch * fb_h;
    uint8_t *src = (uint8_t *)malloc(src_sz);
    uint8_t *dst = (uint8_t *)malloc(fb_sz);
    uint8_t *shadow = (uint8_t *)malloc(fb_sz);
    uint32_t *ref = (uint32_t *)malloc((size_t)fb_w * fb_h * sizeof(uint32_t));
    if (!src || !dst || !shadow || !ref) exit(2);
    fill_src_test(src, src_w, src_h, src_pitch, seed);
    memset(dst, 0xA5, fb_sz);
    memset(shadow, 0xA5, fb_sz);
    uint32_t lut_r[256], lut_g[256], lut_b[256];
    fill_test_luts(lut_r, lut_g, lut_b);
    ref_blit(rot, src, src_w, src_h, src_pitch, ref, fb_w, fb_h, is_rgba,
             lut_active, lut_r, lut_g, lut_b, stretch_fill);

    _Alignas(16) uint32_t tile[32][32];
    uint32_t spans = a740_rot_blit_32x32_ex(
        rot, src, src_w, src_h, src_pitch, dst, shadow, fb_w, fb_h, fb_pitch,
        1, is_rgba, lut_active, lut_r, lut_g, lut_b, tile, stretch_fill);
    uint32_t full_spans = fb_h * ((fb_w + 31u) / 32u);
    CHECKF(spans == full_spans, "%s: force_all spans=%u want %u",
           label, (unsigned)spans, (unsigned)full_spans);

    uint32_t fpx = 0u, fpy = 0u, fgot = 0u, fwant = 0u;
    uint32_t bad = pixels_bad(dst, fb_pitch, ref, fb_w, fb_h, &fpx, &fpy, &fgot, &fwant);
    CHECKF(bad == 0u, "%s: dst mismatch=%u first (%u,%u) got 0x%08x want 0x%08x",
           label, (unsigned)bad, (unsigned)fpx, (unsigned)fpy, (unsigned)fgot, (unsigned)fwant);
    uint32_t pad_bad = padding_bad_bytes(dst, fb_pitch, fb_w, fb_h, 0xA5);
    CHECKF(pad_bad == 0u, "%s: dst padding bytes modified=%u", label, (unsigned)pad_bad);
    bad = pixels_bad(shadow, fb_pitch, ref, fb_w, fb_h, &fpx, &fpy, &fgot, &fwant);
    CHECKF(bad == 0u, "%s: shadow mismatch=%u first (%u,%u) got 0x%08x want 0x%08x",
           label, (unsigned)bad, (unsigned)fpx, (unsigned)fpy, (unsigned)fgot, (unsigned)fwant);
    pad_bad = padding_bad_bytes(shadow, fb_pitch, fb_w, fb_h, 0xA5);
    CHECKF(pad_bad == 0u, "%s: shadow padding bytes modified=%u", label, (unsigned)pad_bad);

    /* Second pass with force_all=0: shadow matches -> 0 spans/writes. */
    spans = a740_rot_blit_32x32_ex(
        rot, src, src_w, src_h, src_pitch, dst, shadow, fb_w, fb_h, fb_pitch,
        0, is_rgba, lut_active, lut_r, lut_g, lut_b, tile, stretch_fill);
    CHECKF(spans == 0u, "%s: second pass spans=%u want 0", label, (unsigned)spans);

    /* Flip alpha byte of every source pixel (preserved by all map modes). */
    for (uint32_t y = 0u; y < src_h; ++y) {
        uint32_t *row = (uint32_t *)(src + (size_t)y * src_pitch);
        for (uint32_t x = 0u; x < src_w; ++x) row[x] ^= 0x80000000u;
    }
    ref_blit(rot, src, src_w, src_h, src_pitch, ref, fb_w, fb_h, is_rgba,
             lut_active, lut_r, lut_g, lut_b, stretch_fill);
    spans = a740_rot_blit_32x32_ex(
        rot, src, src_w, src_h, src_pitch, dst, shadow, fb_w, fb_h, fb_pitch,
        0, is_rgba, lut_active, lut_r, lut_g, lut_b, tile, stretch_fill);
    CHECKF(spans > 0u, "%s: dirty pass spans=0 after source change", label);
    bad = pixels_bad(dst, fb_pitch, ref, fb_w, fb_h, &fpx, &fpy, &fgot, &fwant);
    CHECKF(bad == 0u, "%s: dirty dst mismatch=%u first (%u,%u) got 0x%08x want 0x%08x",
           label, (unsigned)bad, (unsigned)fpx, (unsigned)fpy, (unsigned)fgot, (unsigned)fwant);
    spans = a740_rot_blit_32x32_ex(
        rot, src, src_w, src_h, src_pitch, dst, shadow, fb_w, fb_h, fb_pitch,
        0, is_rgba, lut_active, lut_r, lut_g, lut_b, tile, stretch_fill);
    CHECKF(spans == 0u, "%s: post-dirty clean pass spans=%u want 0", label, (unsigned)spans);

    /* force_all=1 ignores shadow and writes all tile rows again. */
    spans = a740_rot_blit_32x32_ex(
        rot, src, src_w, src_h, src_pitch, dst, shadow, fb_w, fb_h, fb_pitch,
        1, is_rgba, lut_active, lut_r, lut_g, lut_b, tile, stretch_fill);
    CHECKF(spans == full_spans, "%s: force_all rescan spans=%u want %u",
           label, (unsigned)spans, (unsigned)full_spans);

    free(src); free(dst); free(shadow); free(ref);
}

static void test_rotate_small_matrix(void)
{
    static const uint32_t dims[][2] = {
        { 4u, 4u }, { 8u, 4u }, { 4u, 8u }, { 32u, 32u }, { 36u, 32u },
        { 32u, 36u }, { 40u, 52u }, { 76u, 44u }, { 64u, 48u },
        { 5u, 3u }, { 7u, 9u }, { 31u, 33u }, { 33u, 31u },
        { 73u, 45u }, { 100u, 37u }
    };
    static const uint32_t rots[4] = {
        A740_ROT_IDENTITY, A740_ROT_90, A740_ROT_180, A740_ROT_270
    };
    static const char *rot_names[4] = { "ID", "90", "180", "270" };
    char label[160];
    for (size_t di = 0u; di < sizeof(dims) / sizeof(dims[0]); ++di) {
        uint32_t fb_w = dims[di][0];
        uint32_t fb_h = dims[di][1];
        for (size_t ri = 0u; ri < 4u; ++ri) {
            uint32_t rot = rots[ri];
            uint32_t src_w = (rot == A740_ROT_90 || rot == A740_ROT_270) ? fb_h : fb_w;
            uint32_t src_h = (rot == A740_ROT_90 || rot == A740_ROT_270) ? fb_w : fb_h;
            for (int rgba = 0; rgba <= 1; ++rgba) {
                uint32_t pad = (uint32_t)((di + ri + (size_t)rgba) % 3u);
                snprintf(label, sizeof(label), "small %ux%u rot=%s rgba=%d pad=%u",
                         (unsigned)fb_w, (unsigned)fb_h, rot_names[ri], rgba,
                         (unsigned)pad);
                run_rot_case(rot, src_w, src_h, fb_w, fb_h, rgba, 0, 0u, pad,
                             (uint32_t)(di * 17u + ri * 5u + (uint32_t)rgba),
                             label);
            }
        }
    }
}

static void test_rotate_4x4_neon_exact(void)
{
    uint32_t src4[16];
    for (uint32_t y = 0u; y < 4u; ++y) {
        for (uint32_t x = 0u; x < 4u; ++x) {
            uint32_t idx = y * 4u + x;
            src4[idx] = 0xE0000000u | (idx << 16) | ((15u - idx) << 8) | (idx ^ 0x5Au);
        }
    }
    static const uint32_t rots[3] = { A740_ROT_90, A740_ROT_180, A740_ROT_270 };
    for (size_t ri = 0u; ri < 3u; ++ri) {
        uint32_t rot = rots[ri];
        for (int rgba = 0; rgba <= 1; ++rgba) {
            uint32_t dst4[16];
            memset(dst4, 0xEE, sizeof(dst4));
            _Alignas(16) uint32_t tile[32][32];
            uint32_t spans = a740_rot_blit_32x32_ex(
                rot, (const uint8_t *)src4, 4u, 4u, 16u,
                (uint8_t *)dst4, NULL, 4u, 4u, 16u, 1, rgba, 0,
                NULL, NULL, NULL, tile, 0u);
            CHECK_EQ_U32(spans, 4u);
            uint32_t mism = 0u, tile_mism = 0u;
            for (uint32_t py = 0u; py < 4u; ++py) {
                for (uint32_t px = 0u; px < 4u; ++px) {
                    uint32_t spx, spy;
                    if (rot == A740_ROT_90) { spx = 3u - py; spy = px; }
                    else if (rot == A740_ROT_270) { spx = py; spy = 3u - px; }
                    else { spx = 3u - px; spy = 3u - py; }
                    uint32_t raw = src4[spy * 4u + spx];
                    uint32_t want = ref_map_pixel(raw, rgba, 0, NULL, NULL, NULL);
                    if (dst4[py * 4u + px] != want) mism++;
                    if (tile[py][px] != want) tile_mism++;
                }
            }
            CHECKF(mism == 0u, "4x4 NEON rot=%u rgba=%d dst mismatches=%u",
                   (unsigned)rot, rgba, (unsigned)mism);
            /* Only rows 0..3 / cols 0..3 must be populated; row+4 untouched. */
            CHECKF(tile_mism == 0u, "4x4 NEON rot=%u rgba=%d tile_buf mismatches=%u",
                   (unsigned)rot, rgba, (unsigned)tile_mism);
        }
    }
}

static void test_rotate_letterbox_lut_stretch(void)
{
    /* Non-matching source aspect triggers viewport letterbox; bars must stay 0
     * even with a non-trivial LUT; stretch_fill bypasses bars. */
    run_rot_case(A740_ROT_90, 40u, 80u, 64u, 64u, 1, 1, 0u, 1u, 101u,
                 "letterbox rot90 src40x80 fb64x64 rgba LUT");
    run_rot_case(A740_ROT_90, 40u, 80u, 64u, 64u, 1, 1, 1u, 0u, 102u,
                 "stretch   rot90 src40x80 fb64x64 rgba LUT");
    run_rot_case(A740_ROT_IDENTITY, 80u, 40u, 64u, 64u, 0, 1, 0u, 2u, 103u,
                 "letterbox ID src80x40 fb64x64 BGRA LUT");
    run_rot_case(A740_ROT_270, 37u, 53u, 71u, 43u, 1, 1, 0u, 1u, 104u,
                 "letterbox rot270 odd src37x53 fb71x43 LUT");
    run_rot_case(A740_ROT_IDENTITY, 300u, 100u, 128u, 96u, 0, 0, 0u, 3u, 105u,
                 "letterbox ID wide src300x100 fb128x96");

    /* Explicitly assert viewport fit math and black bar bypass with LUT. */
    A740_VIEWPORT v = a740_viewport(40u, 80u, 64u, 64u, A740_ROT_90);
    CHECK_EQ_U32(v.w, 64u);
    CHECK_EQ_U32(v.h, 32u);
    CHECK_EQ_U32(v.x, 0u);
    CHECK_EQ_U32(v.y, 16u);
    uint32_t lut_r[256], lut_g[256], lut_b[256];
    fill_test_luts(lut_r, lut_g, lut_b);
    uint8_t src[40u * 80u * 4u];
    fill_src_test(src, 40u, 80u, 160u, 7u);
    _Alignas(16) uint32_t tile[32][32];
    uint32_t dst[64u * 64u];
    a740_rot_blit_32x32_ex(A740_ROT_90, src, 40u, 80u, 160u, (uint8_t *)dst,
                           NULL, 64u, 64u, 256u, 1, 1, 1, lut_r, lut_g, lut_b,
                           tile, 0u);
    uint32_t nonzero_bar = 0u;
    for (uint32_t py = 0u; py < 64u; ++py) {
        if (py >= v.y && py < v.y + v.h) continue;
        for (uint32_t px = 0u; px < 64u; ++px) {
            if (dst[py * 64u + px] != 0u) nonzero_bar++;
        }
    }
    CHECK_EQ_U32(nonzero_bar, 0u);
}

static void test_rotate_full_frame_3000x2120(void)
{
    const uint32_t fb_w = 3000u, fb_h = 2120u;
    const size_t pixels = (size_t)fb_w * fb_h;
    const size_t bytes = pixels * sizeof(uint32_t);
    const uint32_t exp_spans = fb_h * ((fb_w + 31u) / 32u); /* 2120 * 94 = 199280 */

    uint8_t *portrait_src = (uint8_t *)malloc(bytes); /* 2120x3000 for ROT90/270 */
    uint8_t *landscape_src = (uint8_t *)malloc(bytes); /* 3000x2120 for ROT180 */
    uint8_t *dst = (uint8_t *)malloc(bytes);
    if (!portrait_src || !landscape_src || !dst) exit(2);

    /* Fill deterministic source frames (both are 3000*2120 pixels). */
    for (uint32_t y = 0u; y < 3000u; ++y) {
        uint32_t *row = (uint32_t *)(portrait_src + (size_t)y * 2120u * 4u);
        for (uint32_t x = 0u; x < 2120u; ++x) {
            row[x] = test_src_pixel(x, y, 900u);
        }
    }
    for (uint32_t y = 0u; y < 2120u; ++y) {
        uint32_t *row = (uint32_t *)(landscape_src + (size_t)y * 3000u * 4u);
        for (uint32_t x = 0u; x < 3000u; ++x) {
            row[x] = test_src_pixel(x, y, 901u);
        }
    }
    _Alignas(16) uint32_t tile[32][32];
    static const uint32_t rots[3] = { A740_ROT_90, A740_ROT_180, A740_ROT_270 };
    for (size_t ri = 0u; ri < 3u; ++ri) {
        uint32_t rot = rots[ri];
        const uint8_t *src = (rot == A740_ROT_180) ? landscape_src : portrait_src;
        uint32_t src_w = (rot == A740_ROT_180) ? 3000u : 2120u;
        uint32_t src_h = (rot == A740_ROT_180) ? 2120u : 3000u;
        for (int rgba = 0; rgba <= 1; ++rgba) {
            uint8_t *shadow = NULL;
            if (rot == A740_ROT_90 && rgba == 0) {
                shadow = (uint8_t *)calloc(bytes, 1u);
                if (!shadow) exit(2);
            }
            uint32_t spans = a740_rot_blit_32x32_ex(
                rot, src, src_w, src_h, src_w * 4u, dst, shadow,
                fb_w, fb_h, fb_w * 4u, 1, rgba, 0, NULL, NULL, NULL, tile, 0u);
            CHECKF(spans == exp_spans, "full 3000x2120 rot=%u rgba=%d spans=%u want %u",
                   (unsigned)rot, rgba, (unsigned)spans, (unsigned)exp_spans);
            if (shadow != NULL) {
                CHECK_MEM_EQ(shadow, dst, bytes);
            }
            /* Verify every output pixel against independent mapping:
             * ROT90 : out(px,py) = src[px][2120-1-py] (portrait src 2120x3000)
             * ROT270: out(px,py) = src[3000-1-px][py]
             * ROT180: out(px,py) = src[2120-1-py][3000-1-px] (landscape src 3000x2120) */
            uint32_t mism = 0u;
            uint32_t fpx = 0u, fpy = 0u, got0 = 0u, want0 = 0u;
            for (uint32_t py = 0u; py < fb_h; ++py) {
                const uint32_t *drow = (const uint32_t *)(dst + (size_t)py * fb_w * 4u);
                for (uint32_t px = 0u; px < fb_w; ++px) {
                    uint32_t raw;
                    if (rot == A740_ROT_90) {
                        raw = ((const uint32_t *)(src + (size_t)px * 2120u * 4u))[2119u - py];
                    } else if (rot == A740_ROT_270) {
                        raw = ((const uint32_t *)(src + (size_t)(2999u - px) * 2120u * 4u))[py];
                    } else {
                        raw = ((const uint32_t *)(src + (size_t)(2119u - py) * 3000u * 4u))[2999u - px];
                    }
                    uint32_t want = ref_map_pixel(raw, rgba, 0, NULL, NULL, NULL);
                    if (drow[px] != want) {
                        if (mism == 0u) {
                            fpx = px; fpy = py; got0 = drow[px]; want0 = want;
                        }
                        mism++;
                    }
                }
            }
            CHECKF(mism == 0u, "full 3000x2120 rot=%u rgba=%d mismatch=%u at (%u,%u) got 0x%08x want 0x%08x",
                   (unsigned)rot, rgba, (unsigned)mism, (unsigned)fpx, (unsigned)fpy,
                   (unsigned)got0, (unsigned)want0);
            if (shadow != NULL) {
                /* Second pass: shadow covers all tile rows -> 0 dirty spans. */
                spans = a740_rot_blit_32x32_ex(
                    rot, src, src_w, src_h, src_w * 4u, dst, shadow,
                    fb_w, fb_h, fb_w * 4u, 0, rgba, 0, NULL, NULL, NULL, tile, 0u);
                CHECK_EQ_U32(spans, 0u);
                /* Flip one source pixel -> exactly one dirty output row/tile span. */
                ((uint32_t *)src)[0] ^= 0x80000000u;
                spans = a740_rot_blit_32x32_ex(
                    rot, src, src_w, src_h, src_w * 4u, dst, shadow,
                    fb_w, fb_h, fb_w * 4u, 0, rgba, 0, NULL, NULL, NULL, tile, 0u);
                CHECK_EQ_U32(spans, 1u);
                ((uint32_t *)src)[0] ^= 0x80000000u;
                free(shadow);
            }
        }
    }
    /* Invalid argument / invalid rotation guards. */
    uint32_t dummy_src[16] = { 0 };
    uint32_t dummy_dst[16] = { 0 };
    CHECK_EQ_U32(a740_rot_blit_32x32_ex(0u, (const uint8_t *)dummy_src, 4u, 4u, 16u,
                                        (uint8_t *)dummy_dst, NULL, 4u, 4u, 16u,
                                        1, 0, 0, NULL, NULL, NULL, tile, 0u), 0u);
    CHECK_EQ_U32(a740_rot_blit_32x32_ex(A740_ROT_IDENTITY, NULL, 4u, 4u, 16u,
                                        (uint8_t *)dummy_dst, NULL, 4u, 4u, 16u,
                                        1, 0, 0, NULL, NULL, NULL, tile, 0u), 0u);
    CHECK_EQ_U32(a740_rot_blit_32x32_ex(A740_ROT_IDENTITY, (const uint8_t *)dummy_src, 4u, 4u, 8u,
                                        (uint8_t *)dummy_dst, NULL, 4u, 4u, 16u,
                                        1, 0, 0, NULL, NULL, NULL, tile, 0u), 0u);

    free(portrait_src);
    free(landscape_src);
    free(dst);
}

/* ------------------------------------------------------------------------- */
/* 4. a740_sched.h / a740_sched.c: OPP, thermal, ACD, BCM, DDR BW, hw.c      */
/* ------------------------------------------------------------------------- */

static void test_ifpc_fstate_to_opp(void)
{
    /* Header a740_sched.h:343 documents v1.2.4.0 SM8650 12-level mapping:
     * default/F0=12/9/903MHz, F1=4/5/422MHz, F2=1/1/231MHz. */
    uint32_t gl = 0u, bl = 0u;
    uint64_t hz = 0u;
    A740IfpcFStateToOpp(0u, &gl, &bl, &hz);
    CHECKF(gl == 12u, "A740IfpcFStateToOpp(F0) gpu_lvl=%u want 12", (unsigned)gl);
    CHECKF(bl == 9u, "A740IfpcFStateToOpp(F0) bw_lvl=%u want 9", (unsigned)bl);
    CHECKF(hz == 903000000ULL, "A740IfpcFStateToOpp(F0) freq=%llu want 903000000",
           (unsigned long long)hz);

    gl = bl = 0u; hz = 0u;
    A740IfpcFStateToOpp(1u, &gl, &bl, &hz);
    CHECKF(gl == 4u, "A740IfpcFStateToOpp(F1) gpu_lvl=%u want 4", (unsigned)gl);
    CHECKF(bl == 5u, "A740IfpcFStateToOpp(F1) bw_lvl=%u want 5", (unsigned)bl);
    CHECKF(hz == 422000000ULL, "A740IfpcFStateToOpp(F1) freq=%llu want 422000000",
           (unsigned long long)hz);

    gl = bl = 0u; hz = 0u;
    A740IfpcFStateToOpp(2u, &gl, &bl, &hz);
    CHECKF(gl == 1u, "A740IfpcFStateToOpp(F2) gpu_lvl=%u want 1", (unsigned)gl);
    CHECKF(bl == 1u, "A740IfpcFStateToOpp(F2) bw_lvl=%u want 1", (unsigned)bl);
    CHECKF(hz == 231000000ULL, "A740IfpcFStateToOpp(F2) freq=%llu want 231000000",
           (unsigned long long)hz);

    /* fstate >= 2 clamps to F2 deep idle; NULL outputs are ignored. */
    gl = bl = 0u; hz = 0u;
    A740IfpcFStateToOpp(3u, &gl, &bl, &hz);
    CHECK_EQ_U32(gl, 1u);
    CHECK_EQ_U32(bl, 1u);
    CHECK_EQ_U64(hz, 231000000ULL);
    A740IfpcFStateToOpp(0u, NULL, NULL, NULL);
    A740IfpcFStateToOpp(1u, NULL, &bl, NULL);
    CHECK_EQ_U32(bl, 5u);
}

static void test_thermal_profiles_and_constants(void)
{
    CHECK_EQ_U32(A740_GPU_NUM_OPP_LEVELS, 12u);
    CHECK_EQ_U32(A740_GPU_TOP_OPP_IDX, 11u);
    CHECK_EQ_U32(A740_GPU_TRIP0_MC, 95000);
    CHECK_EQ_U32(A740_GPU_TRIP1_MC, 105000);
    CHECK_EQ_U32(A740_GPU_TRIP_HYST_MC, 5000);
    CHECK_EQ_U32(A740_GPU_TREND_DEADBAND_MC, 500);
    CHECK_EQ_U32(A740_GPU_TRIP0_MAX_COOL, 5u);
    CHECK_EQ_U32(A740_GPU_MAX_COOL_STATE, 11u);
    CHECK_EQ_U32(A740_THERMAL_PASSIVE_POLL_MS, 100u);

    const A740_GPU_THERMAL_PROFILE *p0 = A740GpuThermalGetProfile(0u);
    const A740_GPU_THERMAL_PROFILE *p1 = A740GpuThermalGetProfile(1u);
    const A740_GPU_THERMAL_PROFILE *p2 = A740GpuThermalGetProfile(2u);
    const A740_GPU_THERMAL_PROFILE *p3 = A740GpuThermalGetProfile(3u);
    const A740_GPU_THERMAL_PROFILE *pbig = A740GpuThermalGetProfile(0xffffffffu);
    CHECK(p0 && p1 && p2 && p3 && pbig);
    if (p0 && p1 && p2 && p3 && pbig) {
        CHECK_EQ_U32((uint32_t)p0->trip0_mc, 95000u);
        CHECK_EQ_U32((uint32_t)p0->trip1_mc, 105000u);
        CHECK_EQ_U32((uint32_t)p0->hyst_mc, 5000u);
        CHECK_EQ_U32(p0->trip0_max_cool, 5u);
        CHECK_EQ_U32((uint32_t)p1->trip0_mc, 90000u);
        CHECK_EQ_U32((uint32_t)p1->trip1_mc, 95000u);
        CHECK_EQ_U32((uint32_t)p1->hyst_mc, 3000u);
        CHECK_EQ_U32(p1->trip0_max_cool, 3u);
        CHECK_EQ_U32((uint32_t)p2->trip0_mc, 95000u);
        CHECK_EQ_U32((uint32_t)p2->trip1_mc, 100000u);
        CHECK_EQ_U32((uint32_t)p2->hyst_mc, 4000u);
        CHECK_EQ_U32(p2->trip0_max_cool, 2u);
        CHECK_MEM_EQ(p3, p0, sizeof(*p0));   /* out-of-range clamps to profile 0 */
        CHECK_MEM_EQ(pbig, p0, sizeof(*p0));
    }

    A740_GPU_THERMAL_STATE st;
    memset(&st, 0x5a, sizeof(st));
    A740GpuThermalReset(&st);
    CHECK_EQ_U32((uint32_t)st.prev_peak_mc, 20000u);
    CHECK_EQ_U64(st.last_step_ms, 0u);
    CHECK_EQ_U32(st.cool_state, 0u);
    CHECK_EQ_U32(st.init, 0u);
    CHECK_EQ_U32(st.trip0_active, 0u);
    CHECK_EQ_U32(st.trip1_active, 0u);
    CHECK_EQ_U32(st.profile, 0u);
    A740GpuThermalReset(NULL); /* must not crash */

    uint32_t out = 12345u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStepProfile(NULL, 95000, 0u, 0u, &out), 0u);
    CHECK_EQ_U32(out, 0u);
}

static void test_thermal_step_logic(void)
{
    A740_GPU_THERMAL_STATE st;
    uint32_t cool = 999u;

    /* Null state: returns 0, zeroes out_cool_state. */
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(NULL, 95000, 0u, &cool), 0u);
    CHECK_EQ_U32(cool, 0u);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStepProfile(NULL, 95000, 0u, 0u, NULL), 0u);

    /* Initialization below trip0: no cooling, return 0. */
    A740GpuThermalReset(&st);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 94000, 0u, &cool), 0u);
    CHECK_EQ_U32(cool, 0u);
    CHECK_EQ_U32(st.init, 1u);
    CHECK_EQ_U32(st.cool_state, 0u);
    CHECK_EQ_U32(st.trip0_active, 0u);
    CHECK_EQ_U32(st.trip1_active, 0u);

    /* Initialization at/above trip0: engages cool_state=1 immediately. */
    A740GpuThermalReset(&st);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 95000, 1000u, &cool), 1u);
    CHECK_EQ_U32(cool, 1u);
    CHECK_EQ_U32(st.trip0_active, 1u);
    CHECK_EQ_U32(st.trip1_active, 0u);

    /* 95C trip0 rising ladder (+500 per 100ms -> 1..5, then caps at 5). */
    A740GpuThermalReset(&st);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 95000, 0u, &cool), 1u);
    CHECK_EQ_U32(cool, 1u);
    uint32_t now = 0u;
    int32_t peak = 95000;
    for (uint32_t expect = 2u; expect <= 5u; ++expect) {
        now += 100u; peak += 500;
        int ret = A740GpuThermalStep(&st, peak, now, &cool);
        CHECK_EQ_U32((uint32_t)ret, 1u);
        CHECKF(cool == expect, "trip0 rising cool=%u want %u at peak=%d", (unsigned)cool,
               (unsigned)expect, (int)peak);
    }
    for (uint32_t k = 0u; k < 4u; ++k) {
        now += 100u; peak += 500;
        int ret = A740GpuThermalStep(&st, peak, now, &cool);
        CHECK_EQ_U32((uint32_t)ret, 1u);
        CHECK_EQ_U32(cool, 5u); /* passive equilibrium floor is 5 (629 MHz) */
    }
    /* Falling ladder (-500 per 100ms): 5 -> 4 -> 3 -> 2 -> 1, does not go below 1 while active. */
    for (int expect = 4; expect >= 1; --expect) {
        now += 100u; peak -= 500;
        int ret = A740GpuThermalStep(&st, peak, now, &cool);
        CHECK_EQ_U32((uint32_t)ret, 1u);
        CHECK_EQ_U32(cool, (uint32_t)expect);
    }
    /* Deadband holding at 95C active: small delta keeps state. */
    now += 100u; peak -= 100;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, peak, now, &cool), 1u);
    CHECK_EQ_U32(cool, 1u);

    /* Hysteresis: trip0 released only below 95C - 5C = 90C. */
    now += 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 90000, now, &cool), 1u);
    CHECK_EQ_U32(st.trip0_active, 1u);
    CHECK_EQ_U32(cool, 1u);
    now += 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 89999, now, &cool), 0u);
    CHECK_EQ_U32(st.trip0_active, 0u);
    CHECK_EQ_U32(cool, 0u);

    /* Fresh trip0 activation after release requires reaching 95C again (no sticky hyst). */
    now += 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 90000, now, &cool), 0u);
    CHECK_EQ_U32(st.trip0_active, 0u);
    now += 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 95000, now, &cool), 1u);
    CHECK_EQ_U32(st.trip0_active, 1u);
    CHECK_EQ_U32(cool, 1u);

    /* 105C trip1: every 100ms flat/rising steps +1 up to hard cap 11. */
    A740GpuThermalReset(&st);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 95000, 0u, &cool), 1u);
    now = 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 105000, now, &cool), 1u);
    CHECK_EQ_U32(st.trip1_active, 1u);
    CHECK_EQ_U32(cool, 2u);
    for (uint32_t step = 0u; step < 12u; ++step) {
        now += 100u;
        int ret = A740GpuThermalStep(&st, 105000, now, &cool);
        CHECK_EQ_U32((uint32_t)ret, 1u);
        uint32_t want = (2u + step + 1u <= 11u) ? (2u + step + 1u) : 11u;
        CHECKF(cool == want, "trip1 ladder cool=%u want %u", (unsigned)cool, (unsigned)want);
    }
    CHECK_EQ_U32(cool, 11u);
    CHECK_EQ_U32(A740_GPU_MAX_COOL_STATE, 11u);

    /* Hysteresis: trip1 stays active down to 105C - 5C = 100C; 99.999C releases. */
    now += 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 100000, now, &cool), 1u);
    CHECK_EQ_U32(st.trip1_active, 1u);
    CHECK_EQ_U32(cool, 10u); /* delta=-5000 <= -500 -> decrement */
    now += 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 99999, now, &cool), 1u);
    CHECK_EQ_U32(st.trip1_active, 0u);
    CHECK_EQ_U32(st.trip0_active, 1u);
    CHECK_EQ_U32(cool, 9u); /* deadband, c>max_cool -> relax toward 5 */
    /* Flat at 99999 while trip0 active: c>5 slowly relaxes down to 5 and holds. */
    uint32_t guard = 0u;
    while (st.cool_state > 5u && guard < 20u) {
        now += 100u;
        CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 99999, now, &cool), 1u);
        guard++;
    }
    CHECK_EQ_U32(cool, 5u);
    CHECK_EQ_U32(st.cool_state, 5u);
    CHECK(guard <= 4u);
    now += 100u;
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 99999, now, &cool), 1u);
    CHECK_EQ_U32(cool, 5u);

    /* Sub-100ms poll updates trip hysteresis flags without stepping cool state. */
    A740GpuThermalReset(&st);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 95000, 2000u, &cool), 1u);
    CHECK_EQ_U32(cool, 1u);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 105000, 2050u, &cool), 1u);
    CHECK_EQ_U32(cool, 1u);
    CHECK_EQ_U32(st.trip1_active, 1u);
    CHECK_EQ_U32(st.trip0_active, 1u);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStep(&st, 105000, 2100u, &cool), 1u);
    CHECK_EQ_U32(cool, 2u); /* now delta >= +500 and trip1 active */

    /* Profile switching resets hysteresis bands and applies profile trip0_max_cool. */
    A740GpuThermalReset(&st);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStepProfile(&st, 92000, 0u, 1u, &cool), 1u);
    CHECK_EQ_U32(st.profile, 1u);
    CHECK_EQ_U32(st.trip0_active, 1u);
    CHECK_EQ_U32(cool, 1u);
    CHECK_EQ_U32((uint32_t)A740GpuThermalStepProfile(&st, 92000, 100u, 2u, &cool), 0u);
    CHECK_EQ_U32(st.profile, 2u);
    CHECK_EQ_U32(st.trip0_active, 0u);
    CHECK_EQ_U32(st.trip1_active, 0u);
    CHECK_EQ_U32(cool, 0u);
}

static void test_acd_payload_bcm_ddr(void)
{
    uint32_t pay[A740_HFI_ACD_PAYLOAD_DWORDS];
    static const uint32_t exp_levels[12] = {
        0xC82F5FFDu, 0xC82C5FFDu, 0xC02E5FFDu, 0xC02D5FFDu,
        0xC02A5FFDu, 0x882C5FFDu, 0x882A5FFDu, 0x882A5FFDu,
        0x882A5FFDu, 0x882A5FFDu, 0x882A5FFDu, 0x882A5FFDu
    };
    for (uint32_t i = 0u; i < A740_HFI_ACD_PAYLOAD_DWORDS; ++i) pay[i] = 0xffffffffu;
    A740BuildA750AcdPayload(pay);
    CHECK_EQ_U32(pay[0], 1u);
    CHECK_EQ_U32(pay[1], 0x00001FFEu);
    CHECK_EQ_U32(pay[1] & 0x00000001u, 0u); /* bit0 (OFF) disabled */
    CHECK_EQ_U32(pay[1] & ~0x00001FFEu, 0u);
    CHECK_EQ_U32(pay[2], 1u);
    CHECK_EQ_U32(pay[3], 12u);
    for (uint32_t i = 0u; i < 12u; ++i) {
        CHECK_EQ_U32(pay[4u + i], exp_levels[i]);
    }
    for (uint32_t i = 16u; i < A740_HFI_ACD_PAYLOAD_DWORDS; ++i) {
        CHECK_EQ_U32(pay[i], 0u);
    }

    /* BCM TCS command packing */
    CHECK_EQ_U32(A740BcmTcsCmd(0, 0, 0u, 0u), 0u);
    CHECK_EQ_U32(A740BcmTcsCmd(1, 0, 0x1234u, 0x0567u),
                 (1u << 30) | (0x1234u << 14) | 0x0567u);
    CHECK_EQ_U32(A740BcmTcsCmd(0, 1, 0x1234u, 0x0567u),
                 (1u << 29) | (0x1234u << 14) | 0x0567u);
    CHECK_EQ_U32(A740BcmTcsCmd(1, 1, 0x4000u, 0xffffu),
                 (1u << 30) | (1u << 29) | (0x3fffu << 14) | 0x3fffu);

    /* BCM vote math and clamp range */
    CHECK_EQ_U32(A740BcmComputeVote(0u, 16u, 1050000u, 16u), 0u);
    CHECK_EQ_U32(A740BcmComputeVote(1000u, 0u, 1050000u, 16u), 0u);
    CHECK_EQ_U32(A740BcmComputeVote(1000u, 16u, 0u, 16u), 0u);
    CHECK_EQ_U32(A740BcmComputeVote(1000u, 16u, 1050000u, 0u), 0u);
    CHECK_EQ_U32(A740BcmComputeVote(1u, 16u, 1050000u, 16u), 1u); /* floor 1 */
    CHECK_EQ_U32(A740BcmComputeVote(0xffffffffu, 4u, 1u, 16u), 0x3fffu); /* clamp */
    CHECK_EQ_U32(A740BcmComputeVote(10687500u, 16u, 1050000u, 16u), 10178u);
    CHECK_EQ_U32(A740BcmComputeVote(10687500u, 4u, 1050000u, 4u), 10178u);

    /* A740BuildDdrBwEntry mirrors mainline encode + ACV threshold/bit constants. */
    uint32_t cmds[3] = { 0u, 0u, 0u };
    A740BuildDdrBwEntry(0u, 1050000u, 16u, 1u, 1050000u, 4u, 2u, 3u, cmds);
    CHECK_EQ_U32(cmds[0], 1u << 30);
    CHECK_EQ_U32(cmds[1], 1u << 30);
    CHECK_EQ_U32(cmds[2], 1u << 30);

    A740BuildDdrBwEntry(0u, 1050000u, 16u, 0u, 1050000u, 4u, 0u, 0u, cmds);
    CHECK_EQ_U32(cmds[0], 0u);
    CHECK_EQ_U32(cmds[1], 0u);
    CHECK_EQ_U32(cmds[2], 1u << 30);

    A740BuildDdrBwEntry(10687500u, 1050000u, 16u, 0u, 1050000u, 4u, 1u, 2u, cmds);
    uint32_t v = A740BcmComputeVote(10687500u, 16u, 1050000u, 16u);
    CHECK_EQ_U32(v, A740BcmComputeVote(10687500u, 4u, 1050000u, 4u));
    CHECK_EQ_U32(cmds[0], A740BcmTcsCmd(1, 1, v, v));
    CHECK_EQ_U32(cmds[1], A740BcmTcsCmd(1, 1, v, v));
    CHECK_EQ_U32(cmds[2], A740BcmTcsCmd(1, 1, 0u, A740_SM8550_ACV_PERFMODE_BIT));
    CHECK_EQ_U32(A740_SM8550_ACV_PERFMODE_BIT, 1u << 2);
    CHECK_EQ_U32(A740_SM8550_ACV_PERFMODE_BW_KBPS, 10687500u);

    /* Below threshold: ACV perfmode bit stays clear. */
    A740BuildDdrBwEntry(A740_SM8550_ACV_PERFMODE_BW_KBPS - 1u,
                       1050000u, 16u, 0u, 1050000u, 4u, 1u, 2u, cmds);
    CHECK_EQ_U32(cmds[2], A740BcmTcsCmd(1, 1, 0u, 0u));

    /* Equal VCDs suppress commit bits 0/1; last BCM always commits. */
    A740BuildDdrBwEntry(3000000u, 1050000u, 16u, 0u, 1050000u, 4u, 0u, 0u, cmds);
    uint32_t vs = A740BcmComputeVote(3000000u, 16u, 1050000u, 16u);
    CHECK_EQ_U32(cmds[0], A740BcmTcsCmd(0, 1, vs, vs));
    CHECK_EQ_U32(cmds[1], A740BcmTcsCmd(0, 1, vs, vs));
    CHECK_EQ_U32(cmds[2], A740BcmTcsCmd(1, 1, 0u, 0u));
}

static void test_hw_c_source_opp_and_ifpc(void)
{
    char *path = src_path_for("hw.c");
    char *raw = load_text_file(path);
    CHECKF(raw != NULL, "cannot load src/hw.c from %s", path);
    if (!raw) { free(path); return; }
    char *stripped = strip_c_comments(raw);
    char *norm = compact_ws(stripped);
    CHECK(stripped && norm);
    if (!stripped || !norm) { free(raw); free(stripped); free(norm); free(path); return; }

    /* --- 12-level SM8650 OPP tables (hw.c:2756-2766 / 6803-6809) --- */
    static const uint64_t exp_kGpuLvl[13] = {
        0u, 52u, 56u, 60u, 64u, 80u, 128u, 144u, 192u, 224u, 256u, 320u, 384u
    };
    static const uint64_t exp_kGpuHz[13] = {
        0ULL, 231000000ULL, 310000000ULL, 366000000ULL, 422000000ULL,
        500000000ULL, 578000000ULL, 629000000ULL, 680000000ULL, 720000000ULL,
        770000000ULL, 834000000ULL, 903000000ULL
    };
    static const uint64_t exp_kBwKbps[10] = {
        0u, 2136718u, 3000000u, 6074218u, 6671875u,
        8171875u, 10687500u, 12449218u, 14398437u, 16500000u
    };
    static const uint64_t exp_oppLvl[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    static const uint64_t exp_bwLvl[12] = { 1, 3, 3, 5, 5, 7, 7, 9, 9, 9, 9, 9 };
    static const uint64_t exp_oppHz[12] = {
        231000000ULL, 310000000ULL, 366000000ULL, 422000000ULL,
        500000000ULL, 578000000ULL, 629000000ULL, 680000000ULL,
        720000000ULL, 770000000ULL, 834000000ULL, 903000000ULL
    };
    uint64_t arr[32];
    size_t n;

    n = parse_u64_array(stripped, "kGpuLvl", arr, 16u);
    CHECK_EQ_U32((uint32_t)n, 13u);
    for (size_t i = 0u; i < 13u && i < n; ++i) CHECK_EQ_U64(arr[i], exp_kGpuLvl[i]);

    n = parse_u64_array(stripped, "kGpuHz", arr, 16u);
    CHECK_EQ_U32((uint32_t)n, 13u);
    for (size_t i = 0u; i < 13u && i < n; ++i) CHECK_EQ_U64(arr[i], exp_kGpuHz[i]);

    n = parse_u64_array(stripped, "kBwKbps", arr, 16u);
    CHECK_EQ_U32((uint32_t)n, 10u);
    for (size_t i = 0u; i < 10u && i < n; ++i) CHECK_EQ_U64(arr[i], exp_kBwKbps[i]);

    n = parse_u64_array(stripped, "g_Sm8650GpuOppLvl", arr, 16u);
    CHECK_EQ_U32((uint32_t)n, 12u);
    for (size_t i = 0u; i < 12u && i < n; ++i) {
        CHECKF(arr[i] == exp_oppLvl[i], "g_Sm8650GpuOppLvl[%zu]=%llu want %llu",
               i, (unsigned long long)arr[i], (unsigned long long)exp_oppLvl[i]);
        CHECKF(arr[i] != 0u, "g_Sm8650GpuOppLvl[%zu] must never be level 0 (OFF)", i);
        CHECKF(arr[i] >= 1u && arr[i] <= 12u, "g_Sm8650GpuOppLvl[%zu]=%llu out of 1..12",
               i, (unsigned long long)arr[i]);
    }

    n = parse_u64_array(stripped, "g_Sm8650GpuBwLvl", arr, 16u);
    CHECK_EQ_U32((uint32_t)n, 12u);
    for (size_t i = 0u; i < 12u && i < n; ++i) {
        CHECKF(arr[i] == exp_bwLvl[i], "g_Sm8650GpuBwLvl[%zu]=%llu want %llu",
               i, (unsigned long long)arr[i], (unsigned long long)exp_bwLvl[i]);
        CHECKF(arr[i] != 0u && arr[i] <= 9u, "g_Sm8650GpuBwLvl[%zu]=%llu out of 1..9",
               i, (unsigned long long)arr[i]);
    }

    n = parse_u64_array(stripped, "g_Sm8650GpuOppHz", arr, 16u);
    CHECK_EQ_U32((uint32_t)n, 12u);
    for (size_t i = 0u; i < 12u && i < n; ++i) {
        CHECKF(arr[i] == exp_oppHz[i], "g_Sm8650GpuOppHz[%zu]=%llu want %llu",
               i, (unsigned long long)arr[i], (unsigned long long)exp_oppHz[i]);
        CHECK(arr[i] >= 231000000ULL && arr[i] <= 903000000ULL);
        if (i > 0u) CHECK(arr[i] > arr[i - 1u]);
        CHECK_EQ_U64(arr[i], exp_kGpuHz[i + 1u]); /* OPP level i+1 matches HFI PERF_TBL */
    }
    CHECK_EQ_U64(exp_oppHz[0], 231000000ULL);
    CHECK_EQ_U64(exp_oppHz[11], 903000000ULL);
    for (size_t i = 1u; i < 10u; ++i) CHECK(exp_kBwKbps[i] != 0u); /* BW idx 1..9 valid */

    /* HwSetPowerFState mapping (hw.c:7304-7350). */
    char *body = (char *)calloc(1u, 65536u);
    if (!body) exit(2);
    int got_body = extract_func_body(norm, "NTSTATUSHwSetPowerFState(UINTFState)", body, 65536u);
    CHECK(got_body);
    if (got_body) {
        check_contains(body, "uint32_tgpuLvl=12u,bwLvl=9u;", __FILE__, __LINE__,
                       "HwSetPowerFState top OPP default");
        check_contains(body, "uint64_tfreqHz=A740_MAX_FREQ_HZ;", __FILE__, __LINE__,
                       "HwSetPowerFState top freq default");
        check_contains(body, "if(clamped==1u){gpuLvl=4u;bwLvl=5u;freqHz=422000000ULL;}",
                       __FILE__, __LINE__, "HwSetPowerFState F1 422MHz mapping");
        check_contains(body, "elseif(clamped>=2u){gpuLvl=1u;bwLvl=1u;freqHz=231000000ULL;}",
                       __FILE__, __LINE__, "HwSetPowerFState F2 231MHz mapping");
        check_contains(body, "gpuLvl=g_Sm8650GpuOppLvl[opp];", __FILE__, __LINE__,
                       "HwSetPowerFState F0 table lookup");
        check_contains(body, "bwLvl=g_Sm8650GpuBwLvl[opp];", __FILE__, __LINE__,
                       "HwSetPowerFState F0 bw lookup");
        check_contains(body, "freqHz=g_Sm8650GpuOppHz[opp];", __FILE__, __LINE__,
                       "HwSetPowerFState F0 Hz lookup");
        check_contains(body, "maxAllowed=A740DcvsEffectiveMaxOpp(g_GpuCoolState,profile);",
                       __FILE__, __LINE__, "HwSetPowerFState profile+thermal cap");
        CHECKF(strstr(body, "gpuLvl=0") == NULL, "HwSetPowerFState assigns gpuLvl=0");
        CHECKF(strstr(body, "bwLvl=0") == NULL, "HwSetPowerFState assigns bwLvl=0");
    }
    free(body);

    /* --- IFPC default-off gate + OOB hold/release code-level checks --- */
    check_contains(norm, "staticBOOLEANg_RuntimeIfpcCfg=FALSE;", __FILE__, __LINE__,
                   "hw.c g_RuntimeIfpcCfg default FALSE");
    check_contains(norm, "staticBOOLEANg_OobHeld=FALSE;", __FILE__, __LINE__,
                   "hw.c g_OobHeld initial FALSE");
    check_contains(norm, "staticBOOLEANg_OobReleased=FALSE;", __FILE__, __LINE__,
                   "hw.c g_OobReleased initial FALSE");

    char *fun = (char *)calloc(1u, 8192u);
    if (!fun) exit(2);
    int got_fun = extract_func_body(norm, "staticULONGHwReadEnableRuntimeIfpc(VOID)", fun, 8192u);
    CHECK(got_fun);
    if (got_fun) {
        check_contains(fun, "ULONGlen=0,v=0u;", __FILE__, __LINE__,
                       "HwReadEnableRuntimeIfpc default v=0 (OFF)");
        check_contains(fun, "L\"EnableRuntimeIfpc\"", __FILE__, __LINE__,
                       "HwReadEnableRuntimeIfpc registry value name");
        check_contains(fun, "Services\\\\Adreno750\\\\Parameters", __FILE__, __LINE__,
                       "HwReadEnableRuntimeIfpc registry path");
        check_contains(fun, "return(v!=0u)?1u:0u;", __FILE__, __LINE__,
                       "HwReadEnableRuntimeIfpc nonzero->1 else 0");
    }
    free(fun);
    check_contains(norm, "g_RuntimeIfpcCfg=(HwReadEnableRuntimeIfpc()!=0u);",
                   __FILE__, __LINE__, "g_RuntimeIfpcCfg read at boot/probe");

    /* FEATURE_IFPC must only be sent inside if (g_IfpcEnabled), and g_IfpcEnabled
     * is assigned from g_RuntimeIfpcCfg immediately beforehand (0 => skipped). */
    const char *send_call = "HfiSendWait(hfiVa,5u,11u,hfiMsg,3u,\"FEATURE_IFPC\")";
    uint32_t send_count = 0u;
    for (const char *q = norm; (q = strstr(q, send_call)) != NULL; q++) send_count++;
    CHECKF(send_count == 1u, "hw.c FEATURE_IFPC send count=%u want 1", (unsigned)send_count);
    const char *gate = "g_IfpcEnabled=g_RuntimeIfpcCfg;if(g_IfpcEnabled){"
                       "hfiMsg[0]=9u;hfiMsg[1]=1u;hfiMsg[2]=0x1680u;";
    const char *gp = strstr(norm, gate);
    CHECKF(gp != NULL, "hw.c FEATURE_IFPC not gated by if(g_IfpcEnabled) after cfg assignment");
    if (gp) {
        const char *sp = strstr(gp, send_call);
        CHECKF(sp != NULL && (size_t)(sp - gp) < 400u,
               "hw.c FEATURE_IFPC send not inside g_IfpcEnabled block");
        const char *skipped = strstr(gp, "FEATURE_IFPCskipped");
        CHECKF(skipped != NULL && skipped > sp,
               "hw.c missing else-branch skip log for FEATURE_IFPC");
    }
    check_contains(norm, "g_IfpcEnabled=(g_IfpcEnabled&&g_RuntimeIfpcCfg&&ifpcAccepted)?TRUE:FALSE;",
                   __FILE__, __LINE__, "g_IfpcEnabled narrowed by cfg && ifpcAccepted");
    check_contains(norm, "g_IfpcNegotiated=g_IfpcEnabled;", __FILE__, __LINE__,
                   "g_IfpcNegotiated mirrors g_IfpcEnabled");

    /* OOB_GPU is always requested after DCVS_VOTE, regardless of IFPC; v1.2.8.0 only
     * publishes g_OobHeld=TRUE after stage19 ACK + GxAxiGateOpen + awake verification. */
    check_contains(norm, "W32(g_Gmu,GMU_H2G_SET,1u<<30);",
                   __FILE__, __LINE__, "OOB_GPU request unconditional after DCVS_VOTE");
    check_contains(norm, "g_OobHeld=TRUE;g_OobReleased=FALSE;g_IfpcNegotiated=g_IfpcEnabled;",
                   __FILE__, __LINE__, "OOB_GPU hold flags published only after stage19 awake verify");
    check_contains(norm, "HwIfpcResetOobFlags();",
                   __FILE__, __LINE__, "IFPC/OOB flags cleared on stage17/18/19 failure");
    /* Release only happens when IFPC enabled and OOB currently held/unreleased. */
    check_contains(norm,
                   "if(g_IfpcEnabled&&g_OobHeld&&!g_OobReleased){if(!HwOobReleaseGpuLocked())",
                   __FILE__, __LINE__, "OOB_GPU release gated by g_IfpcEnabled && held");
    /* Keepalive/IFPC load-suppression code runs only under g_IfpcEnabled and released OOB. */
    check_contains(norm,
                   "if(g_IfpcEnabled&&g_HwReady&&g_OobReleased){BOOLEANwantHold=(busyUs*100ULL>=elapsedUs*35ULL);",
                   __FILE__, __LINE__, "IFPC keepalive gated by g_IfpcEnabled");
    check_contains(norm, "HwKeepaliveRefUpdate(TRUE)", __FILE__, __LINE__,
                   "IFPC keepalive hold call present");

    /* --- Actual bug: HW BW_TBL inline ACV encode uses stale SM8550 bit3/16.5GHz --- */
    const char *stale_acv = "if(kbps>=16500000u)data|=(1u<<3)";
    int has_stale_acv = (strstr(norm, stale_acv) != NULL);
    int has_header_acv =
        ((strstr(norm, "kbps>=A740_SM8550_ACV_PERFMODE_BW_KBPS") != NULL &&
          strstr(norm, "data|=A740_SM8550_ACV_PERFMODE_BIT") != NULL) ||
         (strstr(norm, "kbps>=10687500u") != NULL &&
          strstr(norm, "data|=(1u<<2)") != NULL));
    CHECKF(!has_stale_acv && has_header_acv,
           "src/hw.c:2873 HFI BW_TBL ACV perfmode uses stale bit3@16500000; "
           "must use A740_SM8550_ACV_PERFMODE_BIT (1u<<2) @ A740_SM8550_ACV_PERFMODE_BW_KBPS=10687500");

    /* HFI BW_TBL fixed CN0 rows + table addressing sanity (adjacent checks). */
    check_contains(norm, "hfiMsg[11]=0x40000000u;", __FILE__, __LINE__, "BW_TBL CN0 row0");
    check_contains(norm, "cnocRow1Data=0x60000001u;", __FILE__, __LINE__, "BW_TBL CN0 row1");
    check_contains(norm, "hfiMsg[23]=sh0Addr;hfiMsg[24]=mc0Addr;hfiMsg[25]=acvAddr;",
                   __FILE__, __LINE__, "BW_TBL BCM addresses");
    check_contains(norm, "hfiMsg[31u+8u*i+j]=data;", __FILE__, __LINE__,
                   "BW_TBL row addressing");

    free(norm);
    free(stripped);
    free(raw);
    free(path);
}

static void test_msm_c_dmabuf_owner_fail_closed(void)
{
    char *path = src_path_for("msm.c");
    char *raw = load_text_file(path);
    CHECKF(raw != NULL, "cannot load src/msm.c from %s", path);
    if (!raw) { free(path); return; }
    char *stripped = strip_c_comments(raw);
    char *norm = compact_ws(stripped);
    CHECK(stripped && norm);
    if (!stripped || !norm) { free(raw); free(stripped); free(norm); free(path); return; }

    /* MsmDmaBufCallback PIN must fail-closed when OwnerProcess is NULL:
     * g_BoTable is global, so NULL must never bypass the ownership check. */
    check_contains(norm,
                   "if(req->OwnerProcess==NULL){KeReleaseMutex(&g_BoLock,FALSE);req->OutStatus=(int)STATUS_ACCESS_DENIED;return;}",
                   __FILE__, __LINE__,
                   "msm.c MsmDmaBufCallback PIN NULL OwnerProcess -> STATUS_ACCESS_DENIED");
    CHECKF(strstr(norm, "if(req->OwnerProcess!=NULL){BOOLEANowned=FALSE;") == NULL,
           "msm.c MsmDmaBufCallback PIN still has fail-open if (req->OwnerProcess != NULL) guard");

    free(norm);
    free(stripped);
    free(raw);
    free(path);
}

/* ------------------------------------------------------------------------- */
/* 5. dp_hw_core.h: SM8650 DP / QMP / DPU10 Target0 isolation                */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint32_t base;
    uint32_t size;
    const char *name;
} NamedRange;

static int ranges_overlap(const NamedRange *a, const NamedRange *b)
{
    uint64_t ae = (uint64_t)a->base + a->size;
    uint64_t be = (uint64_t)b->base + b->size;
    return ((uint64_t)a->base < be) && ((uint64_t)b->base < ae);
}

static void test_dp_hw_offsets_and_isolation(void)
{
    /* SM8650 DisplayPort controller base: 0x0AF54000 (not SM8550 0x0AE90000). */
    CHECK_EQ_U64(SM8650_PA_DP_AHB, 0x0AF54000ULL);
    CHECK_EQ_U64(SM8650_PA_DP_AUX, 0x0AF54200ULL);
    CHECK_EQ_U64(SM8650_PA_DP_LINK, 0x0AF55000ULL);
    CHECK_EQ_U64(SM8650_PA_DP_P0, 0x0AF56000ULL);
    CHECK_EQ_U64(SM8650_PA_DP_P1, 0x0AF57000ULL);
    CHECK_EQ_U32(SM8650_SZ_DP_ALL, 0x4000u);
    CHECK_EQ_U32(SM8650_DP_AHB_OFFSET, 0x0000u);
    CHECK_EQ_U32(SM8650_DP_AUX_OFFSET, 0x0200u);
    CHECK_EQ_U32(SM8650_DP_LINK_OFFSET, 0x1000u);
    CHECK_EQ_U32(SM8650_DP_P0_OFFSET, 0x2000u);
    CHECK_EQ_U32(SM8650_DP_P1_OFFSET, 0x3000u);
    CHECK_EQ_U64(SM8650_PA_DP_AHB + SM8650_DP_AUX_OFFSET, SM8650_PA_DP_AUX);
    CHECK_EQ_U64(SM8650_PA_DP_AHB + SM8650_DP_LINK_OFFSET, SM8650_PA_DP_LINK);
    CHECK_EQ_U64(SM8650_PA_DP_AHB + SM8650_DP_P0_OFFSET, SM8650_PA_DP_P0);
    CHECK_EQ_U64(SM8650_PA_DP_AHB + SM8650_DP_P1_OFFSET, SM8650_PA_DP_P1);
    CHECK_EQ_U64((uint64_t)SM8650_PA_DP_AHB + SM8650_SZ_DP_ALL,
                 SM8650_PA_DP_AHB + (uint64_t)SM8650_SZ_DP_ALL);
    CHECK_EQ_U64(SM8650_PA_DP_P1 + 0x1000ULL, SM8650_PA_DP_AHB + SM8650_SZ_DP_ALL);

    /* QMP v6 combo PHY base: 0x088E8000, 0x3000 bytes. */
    CHECK_EQ_U64(SM8650_PA_QMP_COMBO, 0x088E8000ULL);
    CHECK_EQ_U32(SM8650_SZ_QMP_COMBO, 0x3000u);
    CHECK_EQ_U32(QMP_V3_COM_BASE, 0x0000u);
    CHECK_EQ_U32(QMP_V3_DP_SERDES_BASE, 0x2000u);
    CHECK_EQ_U32(QMP_V3_DP_TXA_BASE, 0x2200u);
    CHECK_EQ_U32(QMP_V3_DP_TXB_BASE, 0x2600u);
    CHECK_EQ_U32(QMP_V3_DP_PHY_BASE, 0x2A00u);

    /* QMP sub-block register ranges must not collide and stay inside 0x3000. */
    NamedRange qmp[5] = {
        { QMP_V3_COM_BASE,        0x2000u, "QMP COM" },
        { QMP_V3_DP_SERDES_BASE,  0x0200u, "QMP SERDES" },
        { QMP_V3_DP_TXA_BASE,     0x0400u, "QMP TXA" },
        { QMP_V3_DP_TXB_BASE,     0x0400u, "QMP TXB" },
        { QMP_V3_DP_PHY_BASE,     0x0600u, "QMP PHY" }
    };
    for (size_t i = 0u; i < 5u; ++i) {
        CHECKF((uint64_t)qmp[i].base + qmp[i].size <= SM8650_SZ_QMP_COMBO,
               "QMP block %s exceeds SZ_QMP_COMBO", qmp[i].name);
        for (size_t j = i + 1u; j < 5u; ++j) {
            CHECKF(!ranges_overlap(&qmp[i], &qmp[j]),
                   "QMP blocks %s and %s overlap", qmp[i].name, qmp[j].name);
        }
    }
    /* Highest QMP register offsets fit before the next sub-block boundary. */
    CHECK(QPHY_V3_DP_COM_RESET_OVRD_CTRL + 4u <= QMP_V3_DP_SERDES_BASE);
    CHECK(QSERDES_V6_COM_C_READY_STATUS + 4u <=
          (QMP_V3_DP_TXA_BASE - QMP_V3_DP_SERDES_BASE));
    CHECK(QSERDES_V6_TX_VMODE_CTRL1 + 4u <=
          (QMP_V3_DP_TXB_BASE - QMP_V3_DP_TXA_BASE));
    CHECK(QSERDES_V6_TX_VMODE_CTRL1 + 4u <=
          (QMP_V3_DP_PHY_BASE - QMP_V3_DP_TXB_BASE));
    CHECK(QSERDES_V6_DP_PHY_STATUS + 4u <=
          (SM8650_SZ_QMP_COMBO - QMP_V3_DP_PHY_BASE));

    /* DPU10 DP pipeline isolated offsets (relative to g_MdpVa = 0x0AE01000). */
    CHECK_EQ_U32(DPU10_DP_CTL1_OFFSET, 0x16000u);
    CHECK_EQ_U32(DPU10_DP_DMA4_OFFSET, 0x2C000u);
    CHECK_EQ_U32(DPU10_DP_DMA5_OFFSET, 0x2E000u);
    CHECK_EQ_U32(DPU10_DP_INTF0_OFFSET, 0x34000u);
    CHECK_EQ_U32(DPU10_DP_LM4_OFFSET, 0x48000u);
    CHECK_EQ_U32(DPU10_DP_LM5_OFFSET, 0x49000u);
    CHECK_EQ_U32(DPU10_DP_MERGE3D2_OFFSET, 0x50000u);
    CHECK_EQ_U32(DPU10_DP_PP4_OFFSET, 0x6D000u);
    CHECK_EQ_U32(DPU10_DP_PP5_OFFSET, 0x6E000u);
    CHECK_EQ_U32(DPU10_DP_VIG0_TEMPLATE, A740_D10_VIG_BASE); /* template alias, not a block */

    /* DPU10 flush bits and CTL1/INTF register macros fit each block. */
    CHECK_EQ_U32(DPU10_DP_FLUSH_DMA4, 1u << 13);
    CHECK_EQ_U32(DPU10_DP_FLUSH_DMA5, 1u << 14);
    CHECK_EQ_U32(DPU10_DP_FLUSH_LM4, 1u << 10);
    CHECK_EQ_U32(DPU10_DP_FLUSH_LM5, 1u << 20);
    CHECK_EQ_U32(DPU10_DP_FLUSH_MERGE3D2, 1u << 23);
    CHECK_EQ_U32(DPU10_DP_FLUSH_INTF0, 1u << 17);
    CHECK_EQ_U32(DPU10_DP_FLUSH_PERIPH, 1u << 30);
    CHECK_EQ_U32(DPU10_DP_FLUSH_CTL, 1u << 31);
    CHECK_EQ_U32(DPU10_DP_FLUSH_MASK(0), 1u << 13);
    CHECK_EQ_U32(DPU10_DP_FLUSH_MASK(1), (1u << 13) | (1u << 14));
    uint32_t flush_mask = DPU10_DP_FLUSH_DMA4 | DPU10_DP_FLUSH_DMA5 |
        DPU10_DP_FLUSH_LM4 | DPU10_DP_FLUSH_LM5 | DPU10_DP_FLUSH_MERGE3D2 |
        DPU10_DP_FLUSH_INTF0 | DPU10_DP_FLUSH_PERIPH | DPU10_DP_FLUSH_CTL;
    uint32_t pop = 0u;
    for (uint32_t b = 0u; b < 32u; ++b) pop += (flush_mask >> b) & 1u;
    CHECK_EQ_U32(pop, 8u); /* all 8 flush bits distinct */
    CHECK(DPU10_DP_CTL_INTF_MASTER + 4u <= 0x1000u);
    CHECK(DPU10_DP_CTL_PERIPH_FLUSH + 4u <= 0x1000u);
    CHECK(DPU10_DP_INTF_MUX + 4u <= 0x1000u);
    CHECK(DPU10_DP_INTF_STATUS + 4u <= 0x1000u);
    CHECK(DPU10_DP_CTL_START == 0x1Cu);

    /* Target 0 DPU10 blocks (from disp_dpu10_bringup.h + bringup targets). */
    static const NamedRange target0[] = {
        { 0x00000u, 0x00400u, "TOP" },
        { A740_D10_CTL0, 0x1000u, "CTL0" },
        { A740_D10_VIG_BASE + 0u * A740_D10_VIG_STRIDE, 0x2000u, "VIG0" },
        { A740_D10_VIG_BASE + 1u * A740_D10_VIG_STRIDE, 0x2000u, "VIG1" },
        { A740_D10_VIG_BASE + 2u * A740_D10_VIG_STRIDE, 0x2000u, "VIG2" },
        { A740_D10_VIG_BASE + 3u * A740_D10_VIG_STRIDE, 0x2000u, "VIG3" },
        { A740_D10_LM_BASE + 0u * A740_D10_LM_STRIDE, 0x1000u, "LM0" },
        { A740_D10_LM_BASE + 1u * A740_D10_LM_STRIDE, 0x1000u, "LM1" },
        { A740_D10_LM_BASE + 2u * A740_D10_LM_STRIDE, 0x1000u, "LM2" },
        { A740_D10_LM_BASE + 3u * A740_D10_LM_STRIDE, 0x1000u, "LM3" },
        { A740_D10_PP_BASE + 0u * A740_D10_PP_STRIDE, 0x1000u, "PP0" },
        { A740_D10_PP_BASE + 1u * A740_D10_PP_STRIDE, 0x1000u, "PP1" },
        { A740_D10_PP_BASE + 2u * A740_D10_PP_STRIDE, 0x1000u, "PP2" },
        { A740_D10_PP_BASE + 3u * A740_D10_PP_STRIDE, 0x1000u, "PP3" },
        { A740_D10_MERGE3D0, 0x1000u, "MERGE3D0" },
        { A740_D10_MERGE3D1, 0x1000u, "MERGE3D1" },
        { A740_D10_DSC_CMN0, 0x2000u, "DSC0..3 cmn/core/ctl" },
        { A740_D10_INTF1, 0x1000u, "INTF1" },
        { A740_D10_INTF2, 0x1000u, "INTF2" }
    };
    /* Explicitly verify DSC sub-block offsets lie inside the 0x80000..0x81fff range. */
    for (uint32_t i = 0u; i < 4u; ++i) {
        uint32_t cmn = a740_d10_dsc_cmn_off(i);
        uint32_t core = a740_d10_dsc_core_off(i);
        uint32_t ctl = a740_d10_dsc_ctl_off(i);
        CHECK(cmn >= A740_D10_DSC_CMN0 && cmn + 0x1000u <= A740_D10_DSC_CMN0 + 0x2000u);
        CHECK(core >= A740_D10_DSC_CMN0 && core + 0x30u + 27u * 4u <= A740_D10_DSC_CMN0 + 0x2000u);
        CHECK(ctl >= A740_D10_DSC_CMN0 && ctl + 0x18u <= A740_D10_DSC_CMN0 + 0x2000u);
    }

    /* Isolated DP (INTF0) pipeline blocks: none may overlap any Target 0 block. */
    static const NamedRange isolated[] = {
        { DPU10_DP_CTL1_OFFSET, 0x1000u, "CTL1" },
        { DPU10_DP_DMA4_OFFSET, 0x2000u, "DMA4" },
        { DPU10_DP_DMA5_OFFSET, 0x2000u, "DMA5" },
        { DPU10_DP_INTF0_OFFSET, 0x1000u, "INTF0" },
        { DPU10_DP_LM4_OFFSET, 0x1000u, "LM4" },
        { DPU10_DP_LM5_OFFSET, 0x1000u, "LM5" },
        { DPU10_DP_MERGE3D2_OFFSET, 0x1000u, "MERGE3D2" },
        { DPU10_DP_PP4_OFFSET, 0x1000u, "PP4" },
        { DPU10_DP_PP5_OFFSET, 0x1000u, "PP5" }
    };
    const size_t n_target = sizeof(target0) / sizeof(target0[0]);
    const size_t n_iso = sizeof(isolated) / sizeof(isolated[0]);
    for (size_t i = 0u; i < n_iso; ++i) {
        CHECKF((uint64_t)isolated[i].base + isolated[i].size <= 0x83000ULL,
               "isolated %s out of MDP map", isolated[i].name);
        for (size_t j = 0u; j < n_target; ++j) {
            CHECKF(!ranges_overlap(&isolated[i], &target0[j]),
                   "OVERLAP: isolated %s [0x%x..0x%x) vs Target0 %s [0x%x..0x%x)",
                   isolated[i].name, (unsigned)isolated[i].base,
                   (unsigned)(isolated[i].base + isolated[i].size),
                   target0[j].name, (unsigned)target0[j].base,
                   (unsigned)(target0[j].base + target0[j].size));
        }
    }
    for (size_t i = 0u; i < n_iso; ++i) {
        for (size_t j = i + 1u; j < n_iso; ++j) {
            CHECKF(!ranges_overlap(&isolated[i], &isolated[j]),
                   "OVERLAP: isolated %s vs isolated %s",
                   isolated[i].name, isolated[j].name);
        }
    }
    /* All isolated block ends exactly meet the next target0 boundary where adjacent. */
    CHECK_EQ_U32(DPU10_DP_CTL1_OFFSET, A740_D10_CTL0 + 0x1000u);
    CHECK_EQ_U32(DPU10_DP_INTF0_OFFSET + 0x1000u, A740_D10_INTF1);
    CHECK_EQ_U32(DPU10_DP_LM4_OFFSET, A740_D10_LM_BASE + 4u * A740_D10_LM_STRIDE);
    CHECK_EQ_U32(DPU10_DP_MERGE3D2_OFFSET, A740_D10_MERGE3D1 + 0x1000u);
    CHECK_EQ_U32(DPU10_DP_PP4_OFFSET, A740_D10_PP_BASE + 4u * A740_D10_PP_STRIDE);

    /* SM8650 MDP/GCC/DISPCC base + size constants. */
    CHECK_EQ_U64(SM8650_PA_MDP, 0x0AE00000ULL);
    CHECK_EQ_U64(SM8650_PA_MDP + 0x1000ULL, 0x0AE01000ULL); /* g_MdpVa MDP_BASE_PA */
    CHECK_EQ_U64(SM8650_PA_DISPCC, 0x0AF00000ULL);
    CHECK_EQ_U32(SM8650_SZ_DISPCC, 0x20000u);
    CHECK_EQ_U64(SM8650_PA_GCC, 0x00100000ULL);
    CHECK_EQ_U32(SM8650_SZ_GCC, 0x60000u);
    CHECKF(SM8650_GCC_USB3_COM_AUX_CBCR + 4u <= SM8650_SZ_GCC &&
           SM8650_GCC_USB3_COM_AUX_RCGR + 4u <= SM8650_SZ_GCC &&
           SM8650_GCC_USB3_COM_AUX_DIV + 4u <= SM8650_SZ_GCC &&
           SM8650_GCC_USB3_GDSCR + 4u <= SM8650_SZ_GCC &&
           SM8650_GCC_DISP_AHB_CBCR + 4u <= SM8650_SZ_GCC,
           "src/dp_hw_core.h:393-397 SM8650_GCC_* embed 0x00100000 base "
           "(0x139060/0x150018/0x127004) and exceed SM8650_SZ_GCC=0x60000; "
           "offsets relative to GccVa are 0x39060/0x50018/0x27004 (dp.c raw offsets are correct)");
    CHECK(SM8650_DISPCC_MDSS_GDSCR + 4u <= SM8650_SZ_DISPCC);
    CHECK(SM8650_DISPCC_DPTX0_AUX_RCGR + 4u <= SM8650_SZ_DISPCC);
    /* DP window must not overlap MDP/DISPCC windows. */
    CHECK(SM8650_PA_DP_AHB >= SM8650_PA_DISPCC + SM8650_SZ_DISPCC);

    /* FDT MDP node spans 0x0AE00000..0x0AE84000 (0x84000 bytes); g_MdpVa-relative
     * mapping requires 0x84000 - 0x1000 = 0x83000 bytes to include DSC0..3 up to 0x81f84.
     * SM8650_SZ_MDP is currently 0x80000 (latent: unused today, but too small to map DSC). */
    const uint64_t mdp_node_base = 0x0AE00000ULL;
    const uint64_t mdp_node_size = 0x84000ULL;
    CHECK_EQ_U64(mdp_node_base, SM8650_PA_MDP);
    CHECK_EQ_U64(mdp_node_base + mdp_node_size, 0x0AE84000ULL);
    CHECK((uint64_t)SM8650_PA_MDP + 0x1000ULL + 0x82000ULL <=
          mdp_node_base + mdp_node_size); /* DSC end fits FDT node */
    CHECKF(SM8650_SZ_MDP >= 0x83000u,
           "src/dp_hw_core.h:390 SM8650_SZ_MDP=0x%x too small; g_MdpVa map needs >=0x83000 "
           "to cover DPU10 DSC0..3 up to MDP+0x81fff (+0x1000 base = 0x84000 node)",
           (unsigned)SM8650_SZ_MDP);

    /* Dual-LM policy helper (width > 2560 requires both LM4+LM5). */
    A740_DP_TIMING t;
    memset(&t, 0, sizeof(t));
    t.h_active = 2560u;
    CHECK_EQ_U32((uint32_t)a740_dpu10_dp_needs_dual_lm(&t), 0u);
    t.h_active = 2561u;
    CHECK_EQ_U32((uint32_t)a740_dpu10_dp_needs_dual_lm(&t), 1u);
    t.h_active = 3000u;
    CHECK_EQ_U32((uint32_t)a740_dpu10_dp_needs_dual_lm(&t), 1u);
    CHECK_EQ_U32((uint32_t)a740_dpu10_dp_needs_dual_lm(NULL), 0u);
}

/* ------------------------------------------------------------------------- */

int main(void)
{
    fprintf(stdout, "=== Adreno750 v1.2.3.0/v1.2.4.0 host unit tests (ASan+UBSan) ===\n");
    test_color_offsets();
    test_color_gc_sample_and_pair();
    test_color_gc_apply_identity_and_nightlight();
    test_color_readback_refusal_timeout_restore();
    test_bringup_offsets();
    test_bringup_timing();
    test_bringup_dsc_compute_and_pps();
    test_bringup_dsc_program();
    test_bringup_core_and_enable();
    test_bringup_timings_and_custom_vig();
    test_bringup_warm_vs_cold_recovery();
    test_bringup_comment_contract_bug();
    test_rotate_map_pixel_and_neon_helpers();
    test_rotate_small_matrix();
    test_rotate_4x4_neon_exact();
    test_rotate_letterbox_lut_stretch();
    test_rotate_full_frame_3000x2120();
    test_ifpc_fstate_to_opp();
    test_thermal_profiles_and_constants();
    test_thermal_step_logic();
    test_acd_payload_bcm_ddr();
    test_hw_c_source_opp_and_ifpc();
    test_msm_c_dmabuf_owner_fail_closed();
    test_dp_hw_offsets_and_isolation();
    fprintf(stderr, "SUMMARY: checks=%d fails=%d\n", g_checks, g_fails);
    return (g_fails != 0) ? 1 : 0;
}