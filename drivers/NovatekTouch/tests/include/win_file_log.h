#pragma once
/*
 * Host test shim for win_file_log.h: same string formatting helpers as the
 * freestanding kernel version, but ws_log_write appends to an in-memory buffer
 * so tests can assert telemetry log lines without touching the host filesystem.
 */
#include "win_nt_min.h"
#include <string.h>

static char   g_host_log[262144];
static size_t g_host_log_len;

static inline void host_log_reset(void) {
    g_host_log_len = 0U;
    g_host_log[0] = '\0';
}

static inline size_t ws_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static inline void ws_append_str(char *dst, size_t cap, size_t *pos, const char *s) {
    while (s && *s && (*pos + 1U) < cap) dst[(*pos)++] = *s++;
    if (cap) dst[*pos] = '\0';
}

static inline void ws_append_u64(char *dst, size_t cap, size_t *pos, uint64_t v, int hex) {
    char tmp[24];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else if (hex) {
        static const char kHex[] = "0123456789ABCDEF";
        while (v && n < 20) { tmp[n++] = kHex[v & 0xFU]; v >>= 4; }
    } else {
        while (v && n < 20) { tmp[n++] = (char)('0' + (v % 10U)); v /= 10U; }
    }
    while (n > 0 && (*pos + 1U) < cap) dst[(*pos)++] = tmp[--n];
    if (cap) dst[*pos] = '\0';
}

static inline void ws_append_i64(char *dst, size_t cap, size_t *pos, int64_t v) {
    if (v < 0) {
        ws_append_str(dst, cap, pos, "-");
        ws_append_u64(dst, cap, pos, (uint64_t)(-(v + 1)) + 1ULL, 0);
    } else {
        ws_append_u64(dst, cap, pos, (uint64_t)v, 0);
    }
}

static inline void ws_log_write(const WCHAR *path, const char *msg) {
    (void)path;
    if (!msg) return;
    size_t len = ws_strlen(msg);
    size_t room = sizeof(g_host_log) - 1U - g_host_log_len;
    if (len > room) len = room;
    memcpy(g_host_log + g_host_log_len, msg, len);
    g_host_log_len += len;
    g_host_log[g_host_log_len] = '\0';
}

static inline void ws_sleep_ms(uint32_t ms) {
    (void)ms;
}