// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef DARWINBOOT_WINDOW_SIZE_H
#define DARWINBOOT_WINDOW_SIZE_H
// OPD2404 16 GiB SKU: at most 14 GiB (0x380000000) fits the SM8650 high DDR
// bank window (0x880000000..0xC00000000). Allocation still requires one real
// conventional-memory run. This is a parser bound, never a declaration of
// available RAM or an allocation fallback.
static inline int DarwinWindowSizeValid(unsigned long long size) {
  return size >= 0x10000000ULL && size <= 0x380000000ULL && !(size & 0x1fffffULL);
}
#endif
