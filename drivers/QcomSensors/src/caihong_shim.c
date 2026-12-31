/* Minimal freestanding libc shim for KMDF-free Windows ARM64 driver link
 * (covers compiler-emitted memset from aggregate zero-initialisation). */
void *memset(void *dst, int c, __SIZE_TYPE__ n) {
    unsigned char *p = (unsigned char *)dst;
    for (__SIZE_TYPE__ i = 0; i < n; i++) p[i] = (unsigned char)c;
    return dst;
}
void *memcpy(void *dst, const void *src, __SIZE_TYPE__ n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (__SIZE_TYPE__ i = 0; i < n; i++) d[i] = s[i];
    return dst;
}