#pragma once
/*
 * Host test shim for sm8550_mmio.h: CaihongPogo.c only needs mmio_read32 /
 * mmio_write32 helpers (provided by win_nt_min.h on host).
 */
#include <stdint.h>