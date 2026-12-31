#pragma once
/*
 * Host test shim for sm8550_mmio.h: CaihongTouch.c needs only the TLMM base
 * address/size and GPIO stride (mmio_read32/mmio_write32 live in win_nt_min.h).
 */
#include <stdint.h>

#define SM8550_PA_TLMM          0x0F100000ULL
#define SM8550_SZ_TLMM          0x00300000U
#define SM8550_TLMM_GPIO_STRIDE 0x1000U