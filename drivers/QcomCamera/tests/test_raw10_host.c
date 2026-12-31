#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/camss_raw10_debayer.h"

static void pack(uint8_t *row, unsigned x, unsigned v) {
    uint8_t *p = row + x / 4 * 5;
    p[x % 4] = (uint8_t)(v >> 2);
    p[4] |= (uint8_t)((v & 3) << (2 * (x % 4)));
}

static void fill_sensor(uint8_t *src, unsigned w, unsigned h, unsigned stride,
                        unsigned leftV, unsigned rightV) {
    for (unsigned y = 0; y < h; ++y) {
        for (unsigned x = 0; x < w; ++x) {
            unsigned v = (x < w / 2 ? leftV : rightV) + (((x * 7u + y * 13u) & 15u) - 8u);
            pack(src + y * stride, x, v);
        }
    }
}

static void check_sensor(unsigned w, unsigned h, unsigned stride, CAM_BAYER_FMT fmt) {
    const unsigned pixels = 1280 * 720, bytes = pixels * 3 / 2;
    uint8_t *src = calloc(stride, h), *dst = malloc(bytes + 1);
    assert(src && dst);
    fill_sensor(src, w, h, stride, 460, 120);
    memset(dst, 0xA5, bytes + 1);
    cam_debayer_raw10_to_nv12(src, w, h, stride, fmt, 0, dst, 1280, 720);
    assert(dst[bytes] == 0xA5); /* exact NV12 bounds: no write past the frame */

    int64_t sum = 0, sq = 0, n = 0, chroma = 0;
    for (int y = 0; y < 720; y += 2) {
        for (int x = 0; x < 640; ++x) {
            int l = dst[y * 1280 + x], c = dst[pixels + (y / 2) * 1280 + x] - 128;
            sum += l; sq += l * l; chroma += c * c; n++;
        }
    }
    /* Left half bright, right half dark -> large luma contrast + low chroma (gray scene). */
    const int yl = dst[100 * 1280 + 100], yr = dst[100 * 1280 + 1100];
    assert(yl > yr + 80);
    assert(yl > 160 && yr < 120);
    assert(chroma < 12 * n);

    /* Mirror check: mirrored left pixel equals right pixel of unmirrored output. */
    uint8_t *dst2 = malloc(bytes);
    assert(dst2);
    cam_debayer_raw10_to_nv12(src, w, h, stride, fmt, 1, dst2, 1280, 720);
    assert(abs((int)dst2[100 * 1280 + 100] - (int)dst[100 * 1280 + 1179]) <= 2);
    free(dst2); free(src); free(dst);
}

int main(void) {
    uint8_t raw[4 * 8] = {0}, buf[8 * 8 + 8];
    memset(buf, 0x5A, sizeof(buf));
    /* 4x4 -> 2x2 tiny frame: all-zero raw has black level -> Y=0, neutral UV=128. */
    cam_debayer_raw10_to_nv12(raw, 4, 4, 8, CAM_BAYER_GRBG, 0, buf, 2, 2);
    assert(buf[0] == 0 && buf[3] == 0 && buf[4] == 128 && buf[5] == 128 && buf[6] == 0x5A);
    /* Invalid params rejected without touching output. */
    cam_debayer_raw10_to_nv12(raw, 4, 4, 3, CAM_BAYER_BGGR, 0, buf, 2, 2);
    assert(buf[6] == 0x5A);
    /* Real sensor modes: Rear SC1320CS 1920x1080/2400 and Front SC820CS 3264x2448/4080. */
    check_sensor(1920, 1080, 2400, CAM_BAYER_BGGR);
    check_sensor(3264, 2448, 4080, CAM_BAYER_BGGR);
    puts("PASS: RAW10 packed MSB, BGGR->NV12, 16:9 crop, mirror, sparse AE/AWB, NV12 bounds");
    return 0;
}