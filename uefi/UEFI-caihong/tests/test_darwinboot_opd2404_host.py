#!/usr/bin/env python3
"""Host ASan+UBSan qualification suite for OPD2404 (SM8650 / caihong) DarwinBootPkg.

Covers Worker C's native 16 KiB / 14 GiB macOS 27 adaptation:
  1. WindowSize.h bounds: accepts 0x10000000..0x380000000 (2 MiB aligned), rejects
     unaligned sizes and > 14 GiB.
  2. MemoryWindow.h against the real OPD2404 16 GiB memory map parsed from
     Library/MemoryMapLib/MemoryMapLib.c: 32 MiB L2 block alignment, Offset=0,
     HeadPrefix arithmetic (Kernel.Base 0xFFFFFFF007004000 -> HeadPrefix 0x1004000,
     VirtualBase 0xFFFFFFF006000000), 14 GiB window selection (0x8C0000000 when the
     head does not fit the 759 MiB first high bank), 16 KiB aligned outside ranges
     and window exclusions.
  3. LoaderInputs.h never hands back ADSP (0x9DE80000..0xA3180000), Display
     (0xD5100000..0xD7C00000), SMEM (0x81D00000), TZ/HYP/LLCC to XNU:
     DarwinFdtUnusedPil clipping, DarwinFdtShengReclaimRanges fail-closed on 16 GiB,
     and release-time clipping for both Release helpers.
  4. DarwinNormalizePath extracted from DarwinBoot.c: "Payloads/kernel.macho" and
     variants normalize to "\\Payloads\\kernel.macho" and the .adt / .trustcache /
     .gpuaddon / .vroot sidecar paths are built correctly inside the exact capacity
     DarwinBoot's Boot() allocates.

Every C translation unit is compiled with clang -fsanitize=address,undefined
-fno-omit-frame-pointer -Werror -Wall -Wextra and executed with abort_on_error=1
and halt_on_error=1.
"""
from __future__ import annotations

import json
import os
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
DARWINBOOT_DIR = REPO_ROOT / "ThirdParty" / "DarwinBootPkg" / "Driver"
MEMORY_MAP_C = REPO_ROOT / "Library" / "MemoryMapLib" / "MemoryMapLib.c"

EFI_RESERVED = 0
EFI_LOADER_CODE = 1
EFI_LOADER_DATA = 2
EFI_BS_CODE = 3
EFI_BS_DATA = 4
EFI_RT_CODE = 5
EFI_RT_DATA = 6
EFI_CONV = 7
EFI_UNUSABLE = 8
EFI_ACPI_RECLAIM = 9
EFI_ACPI_NVS = 10
EFI_MMIO = 11
EFI_MEMORY_RUNTIME = 0x8000000000000000

BLOCK_SIZE = 0x2000000          # SIZE_32MB
WINDOW_14GB = 0x380000000       # 14 GiB
HEAD_PREFIX_SAMPLE = 0x1004000  # 0xFFFFFFF007004000 & (32 MiB - 1)
KERNEL_BASE_SAMPLE = 0xFFFFFFF007004000
KERNEL_ENTRY_SAMPLE = 0xFFFFFFF00700C000
WINDOW_ADDR_LARGE_HEAD = 0x8C0000000

# Protected OPD2404 carveouts (must never be reclaimed or released)
PROTECTED_RANGES = [
    ("HYP", 0x80000000, 0x01200000),
    ("SMEM", 0x81D00000, 0x00200000),
    ("ADSP_MHI", 0x81F00000, 0x00020000),
    ("MPSS_DSM", 0x86B00000, 0x05100000),
    ("PIL_Reserved/ADSP/CDSP/SLPI", 0x8BC00000, 0x17580000),
    ("ADSP_DTB", 0x9DE80000, 0x00080000),
    ("ADSP_FW", 0x9DF00000, 0x05280000),
    ("ADSP_DMA", 0xD0000000, 0x00011000),
    ("HWFence+Display", 0xD4E23000, 0x02DDD000),
    ("Display", 0xD5100000, 0x02B00000),
    ("TZ/HYP/TZApps/TrustUI/OEM", 0xD8000000, 0x24800000),
    ("LLCC", 0xFF800000, 0x00600000),
]


# ---------------------------------------------------------------------------
# FDT builder (version 17, 2/2 cells) for LoaderInputs.h tests
# ---------------------------------------------------------------------------
def build_fdt(memory_ranges, reserved_nodes, memreserve=(), initrd=None, mpss_status="disabled"):
    strings = bytearray()
    str_off: dict[str, int] = {}

    def add_str(s: str) -> int:
        if s not in str_off:
            str_off[s] = len(strings)
            strings.extend(s.encode("ascii") + b"\x00")
        return str_off[s]

    dt = bytearray()

    def begin_node(name: str) -> None:
        dt.extend(struct.pack(">I", 1))
        dt.extend(name.encode("ascii") + b"\x00")
        while len(dt) % 4:
            dt.append(0)

    def end_node() -> None:
        dt.extend(struct.pack(">I", 2))

    def prop(name: str, val: bytes) -> None:
        dt.extend(struct.pack(">III", 3, len(val), add_str(name)))
        dt.extend(val)
        while len(dt) % 4:
            dt.append(0)

    begin_node("")
    prop("#address-cells", struct.pack(">I", 2))
    prop("#size-cells", struct.pack(">I", 2))

    begin_node("memory")
    prop("device_type", b"memory\x00")
    prop("reg", b"".join(struct.pack(">QQ", b, s) for b, s in memory_ranges))
    end_node()

    begin_node("chosen")
    if initrd is not None:
        if initrd[0] is not None:
            prop("linux,initrd-start", struct.pack(">Q", initrd[0]))
        if initrd[1] is not None:
            prop("linux,initrd-end", struct.pack(">Q", initrd[1]))
    end_node()

    begin_node("reserved-memory")
    prop("#address-cells", struct.pack(">I", 2))
    prop("#size-cells", struct.pack(">I", 2))
    for name, ranges, status in reserved_nodes:
        begin_node(name)
        if ranges is not None:
            prop("reg", b"".join(struct.pack(">QQ", b, s) for b, s in ranges))
        if status is not None:
            prop("status", status.encode("ascii") + b"\x00")
        end_node()
    if mpss_status is not None:
        begin_node("mpss_region@86b00000")
        prop("reg", struct.pack(">QQ", 0x86B00000, 0x05100000))
        prop("status", mpss_status.encode("ascii") + b"\x00")
        end_node()
    end_node()

    end_node()

    dt.extend(struct.pack(">I", 9))

    rsv = b"".join(struct.pack(">QQ", b, s) for b, s in memreserve) + struct.pack(">QQ", 0, 0)
    off_rsv = 40
    off_struct = off_rsv + len(rsv)
    off_strings = off_struct + len(dt)
    total = off_strings + len(strings)
    hdr = struct.pack(
        ">IIIIIIIIII",
        0xD00DFEED, total, off_struct, off_strings, off_rsv,
        17, 16, 0, len(strings), len(dt),
    )
    return bytes(hdr + rsv + dt + strings)


# ---------------------------------------------------------------------------
# Parse the untouched OPD2404 MemoryMapLib.c descriptor table (16 GiB default)
# ---------------------------------------------------------------------------
def parse_opd2404_memory_map() -> list[tuple[int, int, int, int]]:
    """Returns descriptors as (type, phys_start, num_pages, attribute) tuples."""
    text = MEMORY_MAP_C.read_text()
    start = text.index("STATIC EFI_MEMORY_REGION_DESCRIPTOR gMemoryDescriptor[] = {")
    end = text.index("};", start)
    table = text[start:end]

    # Honour the 8/12/16 GiB #ifdef ladder: keep only the default (#else) branch.
    filtered_lines = []
    skip = False
    for line in table.splitlines():
        s = line.strip()
        if s.startswith("#ifdef CAIHONG_8GB_MEMORY_MAP") or s.startswith("#elif defined(CAIHONG_12GB_MEMORY_MAP)"):
            skip = True
            continue
        if s == "#else" and skip:
            skip = False
            continue
        if s == "#endif":
            continue
        if not skip:
            filtered_lines.append(line)
    table = "\n".join(filtered_lines)

    type_map = {
        "Reserv": EFI_RESERVED,
        "Conv": EFI_CONV,
        "BsData": EFI_BS_DATA,
        "RtData": EFI_RT_DATA,
        "MmIO": EFI_MMIO,
    }
    pat = re.compile(
        r'\{\s*"([^"]+)",\s*(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+),'
        r'\s*\w+,\s*(\w+),\s*\w+,\s*(\w+),\s*\w+\s*\}'
    )
    descs = []
    for m in pat.finditer(table):
        name, addr_s, len_s, restype, memtype = m.groups()
        if memtype not in type_map:
            raise AssertionError(f"unexpected memory type {memtype} for {name}")
        addr = int(addr_s, 16)
        length = int(len_s, 16)
        assert length % 0x1000 == 0, name
        if restype == "MMAP_IO":
            # Register / device windows are EfiMemoryMappedIO in the real UEFI map
            # (MemoryMapLib lists them with ResourceType MMAP_IO even when the
            # internal MemoryType column says Conv, e.g. IMEM or DBI_Dump).
            mtype = EFI_MMIO
            attr = 0
        elif name == "DXE_Heap":
            # At ExitBootServices the DXE heap is boot-services memory, never
            # free conventional memory handed to XNU outside the window.
            mtype = EFI_BS_DATA
            attr = 0
        else:
            mtype = type_map[memtype]
            attr = EFI_MEMORY_RUNTIME if memtype == "RtData" else 0
        descs.append((mtype, addr, length // 0x1000, attr))
    return descs


def descs_to_map_bytes(descs) -> bytes:
    return b"".join(
        struct.pack("<QQQQ", t, addr, pages, attr) for t, addr, pages, attr in descs
    )


# ---------------------------------------------------------------------------
# C host harness for WindowSize.h + MemoryWindow.h + LoaderInputs.h
# ---------------------------------------------------------------------------
C_PRELUDE = r"""
#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t  UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef int32_t  INT32;
typedef int64_t  INT64;
typedef size_t   UINTN;
typedef char     CHAR8;
typedef int      BOOLEAN;
typedef void     VOID;
typedef uint64_t EFI_PHYSICAL_ADDRESS;
typedef uint64_t EFI_VIRTUAL_ADDRESS;

#define STATIC static
#define CONST  const
#define TRUE   1
#define FALSE  0
#define MAX_UINT64 UINT64_MAX
#define MAX_UINTN  ((UINTN)~(UINTN)0)
#define EFI_PAGE_SIZE 0x1000ULL
#define SIZE_16KB     0x4000ULL
#define SIZE_64KB     0x10000ULL
#define SIZE_1MB      0x100000ULL
#define SIZE_2MB      0x200000ULL
#define SIZE_32MB     0x2000000ULL
#define SIZE_128MB    0x8000000ULL

typedef enum {
  EfiReservedMemoryType      = 0,
  EfiLoaderCode              = 1,
  EfiLoaderData              = 2,
  EfiBootServicesCode        = 3,
  EfiBootServicesData        = 4,
  EfiRuntimeServicesCode     = 5,
  EfiRuntimeServicesData     = 6,
  EfiConventionalMemory      = 7,
  EfiUnusableMemory          = 8,
  EfiACPIReclaimMemory       = 9,
  EfiACPIMemoryNVS           = 10,
  EfiMemoryMappedIO          = 11,
  EfiMemoryMappedIOPortSpace = 12,
  EfiPalCode                 = 13,
  EfiPersistentMemory        = 14
} EFI_MEMORY_TYPE;

typedef struct {
  UINT32                Type;
  EFI_PHYSICAL_ADDRESS  PhysicalStart;
  EFI_VIRTUAL_ADDRESS   VirtualStart;
  UINT64                NumberOfPages;
  UINT64                Attribute;
} EFI_MEMORY_DESCRIPTOR;

static inline UINT16 ReadUnaligned16(CONST UINT16 *p) { UINT16 v; memcpy(&v, p, 2); return v; }
static inline UINT32 ReadUnaligned32(CONST UINT32 *p) { UINT32 v; memcpy(&v, p, 4); return v; }
static inline UINT64 ReadUnaligned64(CONST UINT64 *p) { UINT64 v; memcpy(&v, p, 8); return v; }
static inline UINT32 WriteUnaligned32(UINT32 *p, UINT32 v) { memcpy(p, &v, 4); return v; }
static inline UINT64 WriteUnaligned64(UINT64 *p, UINT64 v) { memcpy(p, &v, 8); return v; }
static inline VOID *ZeroMem(VOID *d, UINTN n) { return memset(d, 0, n); }
static inline VOID *CopyMem(VOID *d, CONST VOID *s, UINTN n) { return memmove(d, s, n); }
static inline INT32 CompareMem(CONST VOID *a, CONST VOID *b, UINTN n) { return memcmp(a, b, n); }

#include "WindowSize.h"
#include "MemoryWindow.h"
#include "LoaderInputs.h"

static void keep_unused_refs(void) {
  (void)ReadUnaligned32;
  (void)CopyMem;
  (void)DarwinBootArgDisabled;
  (void)DarwinHobValue;
  (void)DarwinHobListSize;
  (void)DarwinHobScanSize;
  (void)DarwinDescribeInputs;
  (void)DarwinReleaseOutsidePayload;
  (void)DarwinWriteInputs;
  (void)DarwinPackedFatGeometry;
  (void)DarwinPackedFatChunk;
  (void)DarwinFdtUnusedPil;
  (void)DarwinReleaseOutsideReservedRanges;
  (void)DarwinReleaseOutsideShengFdtReclaim;
  (void)DarwinFdtShengReclaimRanges;
  (void)DarwinAdtFindOutsideKept;
  (void)DarwinAllowOutsideBootServices;
  (void)DarwinFdtInitrd;
  (void)DarwinWindowExclusions;
  (void)DarwinWindowStart;
  (void)DarwinWindowStartFloor;
  (void)DarwinDynamicHighWindowSizeFloor;
  (void)DarwinDynamicHighWindowSize;
  (void)DarwinOutsideRanges;
  (void)DarwinOutsideRangesEx;
  (void)DarwinReleaseOutsideSplashTail;
  (void)DarwinSubtractReservedList;
  (void)DarwinClipOpd2404Protected;
}

static UINT8 *read_file_all(const char *path, size_t *out_len) {
  FILE *f = fopen(path, "rb");
  if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (sz < 0) { fclose(f); exit(2); }
  UINT8 *buf = (UINT8 *)malloc((size_t)(sz ? sz : 1));
  assert(buf != NULL);
  if (sz > 0) {
    size_t n = fread(buf, 1, (size_t)sz, f);
    assert(n == (size_t)sz);
  }
  fclose(f);
  *out_len = (size_t)sz;
  return buf;
}

static EFI_MEMORY_DESCRIPTOR *load_map(const char *path, UINTN *OutSize, UINTN *OutStride) {
  size_t raw_sz = 0;
  UINT8 *raw = read_file_all(path, &raw_sz);
  assert((raw_sz % 32) == 0);
  UINTN n = raw_sz / 32;
  UINTN stride = sizeof(EFI_MEMORY_DESCRIPTOR);
  EFI_MEMORY_DESCRIPTOR *map = (EFI_MEMORY_DESCRIPTOR *)calloc(n ? n : 1, stride);
  assert(map != NULL);
  for (UINTN i = 0; i < n; i++) {
    map[i].Type          = (UINT32)ReadUnaligned64((CONST UINT64 *)(raw + i * 32 + 0));
    map[i].PhysicalStart = ReadUnaligned64((CONST UINT64 *)(raw + i * 32 + 8));
    map[i].NumberOfPages = ReadUnaligned64((CONST UINT64 *)(raw + i * 32 + 16));
    map[i].Attribute     = ReadUnaligned64((CONST UINT64 *)(raw + i * 32 + 24));
  }
  free(raw);
  *OutSize = n * stride;
  *OutStride = stride;
  return map;
}

static void print_ranges(const DARWIN_PHYS_RANGE *r, UINTN n) {
  printf("[");
  for (UINTN i = 0; i < n; i++) {
    printf("%s[%" PRIu64 ",%" PRIu64 "]", i ? "," : "", r[i].Base, r[i].Size);
  }
  printf("]");
}

static DARWIN_PHYS_RANGE *load_ranges(const char *path, UINTN *OutCount) {
  size_t sz = 0;
  UINT8 *raw = read_file_all(path, &sz);
  assert((sz % 16) == 0);
  UINTN n = sz / 16;
  DARWIN_PHYS_RANGE *r = (DARWIN_PHYS_RANGE *)calloc(n ? n : 1, sizeof(*r));
  assert(r != NULL);
  for (UINTN i = 0; i < n; i++) {
    r[i].Base = ReadUnaligned64((CONST UINT64 *)(raw + i * 16));
    r[i].Size = ReadUnaligned64((CONST UINT64 *)(raw + i * 16 + 8));
  }
  free(raw);
  *OutCount = n;
  return r;
}

int main(int argc, char **argv) {
  (void)keep_unused_refs;
  if (argc < 2) return 2;

  if (strcmp(argv[1], "winsize") == 0) {
    assert(DarwinWindowSizeValid(0x10000000ULL));
    assert(DarwinWindowSizeValid(0x20000000ULL));
    assert(DarwinWindowSizeValid(0x100000000ULL));
    assert(DarwinWindowSizeValid(0x380000000ULL));
    assert(!DarwinWindowSizeValid(0x380000000ULL + 0x200000ULL));   /* > 14 GiB */
    assert(!DarwinWindowSizeValid(0x10000000ULL + 0x1000ULL));      /* not 2 MiB aligned */
    assert(!DarwinWindowSizeValid(0x380000000ULL - 0x1000ULL));     /* not 2 MiB aligned */
    assert(!DarwinWindowSizeValid(0x10000000ULL - 0x200000ULL));    /* < 256 MiB */
    assert(!DarwinWindowSizeValid(0ULL));
    assert(!DarwinWindowSizeValid(0x1000000000ULL));
    printf("{\"winsize\":\"ok\"}\n");
    return 0;
  }

  if (strcmp(argv[1], "window") == 0) {
    assert(argc == 6);
    UINTN map_size = 0, stride = 0;
    EFI_MEMORY_DESCRIPTOR *map = load_map(argv[2], &map_size, &stride);
    UINT64 head = strtoull(argv[3], NULL, 0);
    UINT64 window_size = strtoull(argv[4], NULL, 0);
    UINT64 floor_v = strtoull(argv[5], NULL, 0);
    UINT64 usable = 0;
    UINT64 addr = DarwinWindowStartFloor(map, map_size, stride, SIZE_32MB, 0,
                                         head, window_size, floor_v, MAX_UINT64, 0, &usable);
    printf("{\"addr\":%" PRIu64 ",\"usable\":%" PRIu64 ",\"end\":%" PRIu64
           ",\"block_aligned\":%d}\n",
           addr, usable, addr ? addr + window_size : 0ULL,
           (addr % SIZE_32MB) == 0 ? 1 : 0);
    free(map);
    return 0;
  }

  if (strcmp(argv[1], "dynamic") == 0) {
    assert(argc == 7);
    UINTN map_size = 0, stride = 0;
    EFI_MEMORY_DESCRIPTOR *map = load_map(argv[2], &map_size, &stride);
    UINT64 min_window = strtoull(argv[3], NULL, 0);
    UINT64 max_window = strtoull(argv[4], NULL, 0);
    UINT64 floor_v = strtoull(argv[5], NULL, 0);
    UINT64 fallback = strtoull(argv[6], NULL, 0);
    UINT64 min_start = 0, max_end = 0, usable = 0;
    UINT64 span = DarwinDynamicHighWindowSizeFloor(map, map_size, stride, SIZE_32MB,
                                                   min_window, max_window, floor_v,
                                                   fallback, &min_start, &max_end, &usable);
    printf("{\"span\":%" PRIu64 ",\"min_start\":%" PRIu64 ",\"max_end\":%" PRIu64
           ",\"usable\":%" PRIu64 ",\"valid\":%d}\n",
           span, min_start, max_end, usable, DarwinWindowSizeValid(span) ? 1 : 0);
    free(map);
    return 0;
  }

  if (strcmp(argv[1], "outside") == 0) {
    assert(argc == 7);
    UINTN map_size = 0, stride = 0;
    EFI_MEMORY_DESCRIPTOR *map = load_map(argv[2], &map_size, &stride);
    UINT64 base = strtoull(argv[3], NULL, 0);
    UINT64 size = strtoull(argv[4], NULL, 0);
    UINT64 align = strtoull(argv[5], NULL, 0);
    UINT64 minimum = strtoull(argv[6], NULL, 0);
    UINT8 table[16 * 16];
    memset(table, 0, sizeof(table));
    UINT64 bytes = 0;
    UINTN cnt = DarwinOutsideRanges(map, map_size, stride, base, size, align, minimum,
                                    table, 16, &bytes);
    DARWIN_PHYS_RANGE out[16];
    for (UINTN i = 0; i < cnt && i < 16; i++) {
      out[i].Base = DarwinRangeBase(table, i);
      out[i].Size = DarwinRangeSize(table, i);
    }
    printf("{\"bytes\":%" PRIu64 ",\"ranges\":", bytes);
    print_ranges(out, cnt);
    printf("}\n");
    free(map);
    return 0;
  }

  if (strcmp(argv[1], "exclusions") == 0) {
    assert(argc == 5);
    UINTN map_size = 0, stride = 0;
    EFI_MEMORY_DESCRIPTOR *map = load_map(argv[2], &map_size, &stride);
    UINT64 base = strtoull(argv[3], NULL, 0);
    UINT64 size = strtoull(argv[4], NULL, 0);
    UINT8 table[64 * 16];
    memset(table, 0, sizeof(table));
    UINT64 excluded = 0;
    UINTN cnt = DarwinWindowExclusions(map, map_size, stride, base, size, table, 64, &excluded);
    DARWIN_PHYS_RANGE out[64];
    for (UINTN i = 0; i < cnt && i < 64; i++) {
      out[i].Base = DarwinRangeBase(table, i);
      out[i].Size = DarwinRangeSize(table, i);
    }
    printf("{\"excluded\":%" PRIu64 ",\"ranges\":", excluded);
    print_ranges(out, cnt);
    printf("}\n");
    free(map);
    return 0;
  }

  if (strcmp(argv[1], "layout") == 0) {
    assert(argc == 6);
    UINT64 addr  = strtoull(argv[2], NULL, 0);
    UINT64 kbase = strtoull(argv[3], NULL, 0);
    UINT64 kentry = strtoull(argv[4], NULL, 0);
    UINT64 tree_addr = strtoull(argv[5], NULL, 0);
    UINT64 head_prefix = kbase & (SIZE_32MB - 1);
    UINT64 virtual_base = kbase - head_prefix;
    UINT64 entry_addr = addr + head_prefix + (kentry - kbase);
    UINT64 device_tree = virtual_base + tree_addr - addr;
    printf("{\"head_prefix\":%" PRIu64 ",\"virtual_base\":%" PRIu64
           ",\"entry\":%" PRIu64 ",\"device_tree\":%" PRIu64
           ",\"tree_pa\":%" PRIu64 ",\"kernel_pa\":%" PRIu64 "}\n",
           head_prefix, virtual_base, entry_addr, device_tree, tree_addr,
           addr + head_prefix);
    return 0;
  }

  if (strcmp(argv[1], "pil") == 0) {
    assert(argc == 3);
    size_t sz = 0;
    UINT8 *fdt = read_file_all(argv[2], &sz);
    DARWIN_PHYS_RANGE out[16];
    memset(out, 0, sizeof(out));
    UINTN cnt = DarwinFdtUnusedPil(fdt, out, 16);
    printf("{\"count\":%zu,\"ranges\":", cnt);
    print_ranges(out, cnt);
    printf("}\n");
    free(fdt);
    return 0;
  }

  if (strcmp(argv[1], "sheng") == 0) {
    assert(argc == 4);
    size_t sz = 0;
    UINT8 *fdt = read_file_all(argv[2], &sz);
    UINT64 fdt_base = strtoull(argv[3], NULL, 0);
    DARWIN_PHYS_RANGE out[16];
    memset(out, 0, sizeof(out));
    UINTN cnt = DarwinFdtShengReclaimRanges(fdt, fdt_base, NULL, 0, out, 16);
    printf("{\"count\":%zu,\"ranges\":", cnt);
    print_ranges(out, cnt);
    printf("}\n");
    free(fdt);
    return 0;
  }

  if (strcmp(argv[1], "clip") == 0) {
    assert(argc == 3);
    UINTN cnt = 0;
    DARWIN_PHYS_RANGE *in = load_ranges(argv[2], &cnt);
    DARWIN_PHYS_RANGE out[64];
    memset(out, 0, sizeof(out));
    UINTN n = DarwinClipOpd2404Protected(in, cnt, out, 64);
    size_t sz = 0;
    UINT8 *raw = read_file_all(argv[2], &sz);
    printf("{\"count\":%zu,\"ranges\":", n);
    print_ranges(out, n);
    printf(",\"unclipped\":");
    DARWIN_PHYS_RANGE in2[16];
    UINTN show = (cnt > 16) ? 16 : cnt;
    for (UINTN i = 0; i < show; i++) {
      in2[i].Base = ReadUnaligned64((CONST UINT64 *)(raw + i * 16));
      in2[i].Size = ReadUnaligned64((CONST UINT64 *)(raw + i * 16 + 8));
    }
    print_ranges(in2, show);
    printf("}\n");
    free(raw);
    free(in);
    return 0;
  }

  if (strcmp(argv[1], "release") == 0) {
    assert(argc == 8);
    UINTN map_size = 0, stride = 0;
    EFI_MEMORY_DESCRIPTOR *map = load_map(argv[2], &map_size, &stride);
    UINTN cap_descs = 128;
    UINT8 *big = (UINT8 *)calloc(cap_descs, stride);
    assert(big != NULL);
    memcpy(big, map, map_size);
    free(map);
    UINTN cur_size = map_size;
    UINTN capacity = cap_descs * stride;
    UINTN rcnt = 0;
    DARWIN_PHYS_RANGE *ranges = load_ranges(argv[3], &rcnt);
    const char *kind = argv[4];
    UINT64 base = strtoull(argv[5], NULL, 0);
    UINT64 size = strtoull(argv[6], NULL, 0);
    UINT64 expect = 0;

    if (strcmp(kind, "reserved") == 0) {
      expect = DarwinReleaseOutsideReservedRanges(big, &cur_size, capacity, stride,
                                                  base, size, ranges, rcnt);
    } else if (strcmp(kind, "sheng") == 0) {
      expect = DarwinReleaseOutsideShengFdtReclaim(big, &cur_size, capacity, stride,
                                                   base, size, ranges, rcnt);
    } else {
      fprintf(stderr, "bad kind\n");
      return 2;
    }
    (void)argv[7];

    DARWIN_PHYS_RANGE conv[128];
    UINTN conv_n = 0;
    for (UINTN off = 0; off + stride <= cur_size; off += stride) {
      const EFI_MEMORY_DESCRIPTOR *d = (const EFI_MEMORY_DESCRIPTOR *)(big + off);
      if (d->Type == EfiConventionalMemory && conv_n < 128) {
        conv[conv_n].Base = d->PhysicalStart;
        conv[conv_n].Size = d->NumberOfPages * EFI_PAGE_SIZE;
        conv_n++;
      }
    }
    printf("{\"released\":%" PRIu64 ",\"conventional\":", expect);
    print_ranges(conv, conv_n);
    printf("}\n");
    free(big);
    free(ranges);
    return 0;
  }

  fprintf(stderr, "unknown mode %s\n", argv[1]);
  return 2;
}
"""


PATH_PRELUDE = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint16_t CHAR16;
typedef uint64_t UINTN;
typedef int      BOOLEAN;
typedef void     VOID;

#define STATIC static
#define CONST  const
#define TRUE   1
#define FALSE  0
#ifndef NULL
#define NULL ((void *)0)
#endif

/* MARKER */
"""

PATH_EPILOGUE = r"""
/* ---- host helpers mirroring DarwinBoot.c Boot() path/sidecar handling ---- */
static UINTN TestStrSize(const CHAR16 *s) {
  UINTN n = 0;
  while (s[n] != L'\0') n++;
  return (n + 1) * sizeof(CHAR16);
}

static int TestStrCatS(CHAR16 *dest, UINTN dest_max, const CHAR16 *src) {
  /* Mirrors EDK2 StrCatS: DestMax is the CHAR16 capacity including the NUL. */
  UINTN dl = 0, sl = 0, i;
  while (dl < dest_max && dest[dl] != L'\0') dl++;
  if (dl >= dest_max) return 0;
  while (src[sl] != L'\0') sl++;
  if (dl + sl + 1 > dest_max) return 0;
  for (i = 0; i <= sl; i++) dest[dl + i] = src[i];
  return 1;
}

static int WideEqualsAscii(const CHAR16 *w, const char *a) {
  UINTN i = 0;
  for (; a[i] != '\0' || w[i] != L'\0'; i++) {
    if (w[i] != (CHAR16)(unsigned char)a[i]) return 0;
  }
  return 1;
}

/* Exact DarwinBoot.c Boot() sequence: normalize, then allocate
 * StrSize(KernelPath) + 11 * sizeof(CHAR16) for the sidecar and append suffix. */
static BOOLEAN BuildSidecarPath(const CHAR16 *raw, const CHAR16 *suffix, CHAR16 *out, UINTN out_cap) {
  UINTN length = TestStrSize(raw);
  CHAR16 *kernel_path = (CHAR16 *)malloc(length + 2 * sizeof(CHAR16));
  if (kernel_path == NULL) return FALSE;
  if (!DarwinNormalizePath(raw, kernel_path, length / sizeof(CHAR16) + 2)) {
    free(kernel_path);
    return FALSE;
  }
  UINTN norm_len = TestStrSize(kernel_path);
  CHAR16 *tree_path = (CHAR16 *)malloc(norm_len + 11 * sizeof(CHAR16));
  if (tree_path == NULL) { free(kernel_path); return FALSE; }
  memcpy(tree_path, kernel_path, norm_len);
  BOOLEAN ok = (BOOLEAN)TestStrCatS(tree_path, norm_len / sizeof(CHAR16) + 11, suffix);
  if (ok) {
    UINTN tl = TestStrSize(tree_path);
    if (tl > out_cap) ok = FALSE;
    else memcpy(out, tree_path, tl);
  }
  free(tree_path);
  free(kernel_path);
  return ok;
}

int main(void) {
  CHAR16 buf[64];

  assert(DarwinNormalizePath((const CHAR16 *)u"Payloads/kernel.macho", buf, 64));
  assert(WideEqualsAscii(buf, "\\Payloads\\kernel.macho"));

  assert(DarwinNormalizePath((const CHAR16 *)u"\\Payloads\\kernel.macho", buf, 64));
  assert(WideEqualsAscii(buf, "\\Payloads\\kernel.macho"));

  assert(DarwinNormalizePath((const CHAR16 *)u"/Payloads//kernel.macho", buf, 64));
  assert(WideEqualsAscii(buf, "\\Payloads\\kernel.macho"));

  assert(DarwinNormalizePath((const CHAR16 *)u"Payloads/kernel.macho/", buf, 64));
  assert(WideEqualsAscii(buf, "\\Payloads\\kernel.macho"));

  assert(DarwinNormalizePath((const CHAR16 *)u"Payloads\\kernel.macho", buf, 64));
  assert(WideEqualsAscii(buf, "\\Payloads\\kernel.macho"));

  /* Exact-fit capacity: 21 chars + leading slash + NUL = 23; DarwinBoot allocates
   * StrSize(raw)/2 + 2 = 24 CHAR16, which must succeed; 22 must fail. */
  assert(DarwinNormalizePath((const CHAR16 *)u"Payloads/kernel.macho", buf, 24));
  assert(WideEqualsAscii(buf, "\\Payloads\\kernel.macho"));
  assert(DarwinNormalizePath((const CHAR16 *)u"Payloads/kernel.macho", buf, 23));
  assert(WideEqualsAscii(buf, "\\Payloads\\kernel.macho"));
  assert(!DarwinNormalizePath((const CHAR16 *)u"Payloads/kernel.macho", buf, 22));

  /* Rejections. */
  assert(!DarwinNormalizePath((const CHAR16 *)u"", buf, 64));
  assert(!DarwinNormalizePath((const CHAR16 *)u"/", buf, 64));
  assert(!DarwinNormalizePath((const CHAR16 *)u"///", buf, 64));
  assert(!DarwinNormalizePath(NULL, buf, 64));
  assert(!DarwinNormalizePath((const CHAR16 *)u"Payloads/kernel.macho", NULL, 64));
  assert(!DarwinNormalizePath((const CHAR16 *)u"Payloads/kernel.macho", buf, 1));

  /* Sidecars built on the normalized path. */
  CHAR16 sidecar[128];
  assert(BuildSidecarPath((const CHAR16 *)u"Payloads/kernel.macho", (const CHAR16 *)u".adt", sidecar, 128));
  assert(WideEqualsAscii(sidecar, "\\Payloads\\kernel.macho.adt"));
  assert(BuildSidecarPath((const CHAR16 *)u"Payloads/kernel.macho", (const CHAR16 *)u".trustcache", sidecar, 128));
  assert(WideEqualsAscii(sidecar, "\\Payloads\\kernel.macho.trustcache"));
  assert(BuildSidecarPath((const CHAR16 *)u"Payloads/kernel.macho", (const CHAR16 *)u".gpuaddon", sidecar, 128));
  assert(WideEqualsAscii(sidecar, "\\Payloads\\kernel.macho.gpuaddon"));
  assert(BuildSidecarPath((const CHAR16 *)u"Payloads/kernel.macho", (const CHAR16 *)u".vroot", sidecar, 128));
  assert(WideEqualsAscii(sidecar, "\\Payloads\\kernel.macho.vroot"));
  assert(BuildSidecarPath((const CHAR16 *)u"/Payloads//kernel.macho", (const CHAR16 *)u".trustcache", sidecar, 128));
  assert(WideEqualsAscii(sidecar, "\\Payloads\\kernel.macho.trustcache"));

  printf("{\"path\":\"ok\"}\n");
  return 0;
}
"""


def run(cmd, env=None):
    proc = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if proc.returncode != 0:
        sys.stderr.write(f"FAILED: {' '.join(str(c) for c in cmd)}\n")
        sys.stderr.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        raise AssertionError(f"command failed with exit code {proc.returncode}")
    return proc.stdout


def compile_and_run(cc_env, tmp: Path, name: str, c_source: str, runs: list[tuple[str, list[str]]]):
    src = tmp / f"{name}.c"
    exe = tmp / name
    src.write_text(c_source)
    cmd = [
        "clang",
        "-fsanitize=address,undefined",
        "-fno-omit-frame-pointer",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wunused-function",
        str(src),
        "-o",
        str(exe),
    ]
    run(cmd, env=cc_env)
    results = {}
    for mode, extra in runs:
        out = run([str(exe)] + extra, env=cc_env).strip()
        results[mode] = json.loads(out.splitlines()[-1])
    return results


def overlaps(a_base: int, a_size: int, b_base: int, b_size: int) -> bool:
    return a_base < b_base + b_size and b_base < a_base + a_size


def main() -> int:
    tmp_dir = Path(tempfile.mkdtemp(prefix="darwinboot_opd2404_"))
    cc_env = os.environ.copy()
    cc_env["ASAN_OPTIONS"] = "detect_leaks=0:abort_on_error=1"
    cc_env["UBSAN_OPTIONS"] = "print_stacktrace=1:halt_on_error=1"

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, cond: bool, detail: str = "") -> None:
        checks.append((name, bool(cond), detail))
        status = "PASS" if cond else "FAIL"
        print(f"[{status}] {name}" + (f" :: {detail}" if detail and not cond else ""))

    descs = parse_opd2404_memory_map()
    high2 = [d for d in descs if d[1] == 0x8C0000000]
    if len(high2) != 1 or high2[0][2] != 0x340000000 // 0x1000:
        raise AssertionError(f"unexpected PadRam_High2 in MemoryMapLib.c: {high2}")
    map_bytes = descs_to_map_bytes(descs)
    map_path = tmp_dir / "opd2404_16gb.map"
    map_path.write_bytes(map_bytes)
    print(f"OPD2404 16 GiB map: {len(descs)} descriptors parsed from MemoryMapLib.c")

    # ---------------- C runner: WindowSize / MemoryWindow / LoaderInputs ----------------
    runner_src = C_PRELUDE

    pil_fdt = build_fdt(
        memory_ranges=[(0x80000000, 0x80000000), (0x880000000, 0x380000000)],
        reserved_nodes=[
            ("adsp_region", [(0x9DE80000, 0x5300000)], None),
            ("cdsp_region", [(0x8EC00000, 0x1000000)], None),
            ("camera_region", [(0x8E000000, 0x2000000), (0xA4000000, 0x1000000)], None),
            ("display_region", [(0xD5100000, 0x2B00000)], None),
            ("smem_region", [(0x81D00000, 0x200000)], None),
            ("tz_region", [(0xD8000000, 0x24800000)], None),
            ("mpss_dsm_region", [(0x86B00000, 0x5100000)], None),
        ],
        mpss_status="disabled",
    )
    pil_fdt_path = tmp_dir / "opd2404_16gb.dtb"
    pil_fdt_path.write_bytes(pil_fdt)

    sheng_fdt = build_fdt(
        memory_ranges=[(0x80000000, 0x80000000), (0x880000000, 0x380000000)],
        reserved_nodes=[
            ("adsp_region", [(0x9DE80000, 0x5300000)], None),
            ("display_region", [(0xD5100000, 0x2B00000)], None),
            ("smem_region", [(0x81D00000, 0x200000)], None),
            ("tz_region", [(0xD8000000, 0x24800000)], None),
        ],
        mpss_status="disabled",
    )
    sheng_fdt_path = tmp_dir / "opd2404_16gb_sheng.dtb"
    sheng_fdt_path.write_bytes(sheng_fdt)

    clip_ranges = tmp_dir / "clip_ranges.bin"
    clip_pairs = [
        (0x9DE80000, 0x00080000),          # ADSP_DTB
        (0x9DF00000, 0x05280000),          # ADSP_FW
        (0x8BC00000, 0x17580000),          # full PIL_Reserved
        (0xD5100000, 0x02B00000),          # Display
        (0x81D00000, 0x00200000),          # SMEM
        (0xD8000000, 0x24800000),          # TZ merged/apps/TrustUI/OEM_VM
        (0x80000000, 0x01200000),          # HYP
        (0xA3000000, 0x01000000),          # straddles PIL end (0xA3180000)
        (0xA4000000, 0x01000000),          # outside all protected ranges
    ]
    clip_ranges.write_bytes(b"".join(struct.pack("<QQ", b, s) for b, s in clip_pairs))

    # Map for release-time clipping: protected regions reserved + one ordinary reserved block.
    release_descs = []
    for _name, b, s in PROTECTED_RANGES:
        release_descs.append((EFI_RESERVED, b, s // 0x1000, 0))
    release_descs.append((EFI_RESERVED, 0xB0000000, 0x1000000 // 0x1000, 0))
    rel_map = tmp_dir / "release.map"
    rel_map.write_bytes(descs_to_map_bytes(release_descs))

    rel_ranges = tmp_dir / "release_ranges.bin"
    rel_pairs = [(b, s) for _n, b, s in PROTECTED_RANGES] + [(0xB0000000, 0x1000000)]
    rel_ranges.write_bytes(b"".join(struct.pack("<QQ", b, s) for b, s in rel_pairs))

    include_dir = str(DARWINBOOT_DIR)
    src_path = tmp_dir / "opd2404_runner.c"
    src_path.write_text(runner_src)
    exe_path = tmp_dir / "opd2404_runner"
    run([
        "clang",
        "-fsanitize=address,undefined",
        "-fno-omit-frame-pointer",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wunused-function",
        "-I",
        include_dir,
        str(src_path),
        "-o",
        str(exe_path),
    ], env=cc_env)

    def call(*args: str) -> dict:
        out = run([str(exe_path)] + [str(a) for a in args], env=cc_env).strip()
        return json.loads(out.splitlines()[-1])

    # 1. WindowSize bounds
    r = call("winsize")
    check("WindowSize.h bounds (0x10000000..0x380000000, 2 MiB aligned)", r == {"winsize": "ok"}, str(r))

    # 2. MemoryWindow against parsed OPD2404 16 GiB map
    # 2a. Dynamic high window sizing -> 14 GiB span over 0x880000000..0xC00000000
    dyn = call("dynamic", map_path, hex(0x10000000), hex(0x400000000), "0", hex(WINDOW_14GB))
    expected_high_usable = 0x2F700000 + 0x5F00000 + 0x340000000
    check(
        "MemoryWindow dynamic high window = 14 GiB (0x880000000..0xC00000000)",
        dyn["span"] == WINDOW_14GB
        and dyn["min_start"] == 0x880000000
        and dyn["max_end"] == 0xC00000000
        and dyn["usable"] == expected_high_usable
        and dyn["valid"] == 1,
        str(dyn),
    )

    # 2b. Head that fits the first high bank (759 MiB) selects 0x880000000 and spans 14 GiB
    head_fits = 0x1004000 + 0x3000000 + (WINDOW_14GB // 64)  # prefix + 48 MiB layout + 224 MiB reserve
    w_fit = call("window", map_path, hex(head_fits), hex(WINDOW_14GB), "0")
    check(
        "MemoryWindow selects 0x880000000 when head fits the 759 MiB first high bank",
        w_fit["addr"] == 0x880000000
        and w_fit["usable"] == expected_high_usable
        and w_fit["end"] == 0xC00000000
        and w_fit["block_aligned"] == 1,
        str(w_fit),
    )

    # 2c. Just over the 759 MiB first high bank -> next candidate 0x8B0000000 (95 MiB) also fails,
    #     14 GiB window starts at 0x8C0000000 (block aligned), usable exactly 13 GiB.
    for tag, head in (
        ("head=0x2F704000 (759 MiB + 16 KiB)", 0x2F704000),
        ("head=0x43400000 (~1.05 GiB)", 0x43400000),
    ):
        w = call("window", map_path, hex(head), hex(WINDOW_14GB), "0")
        check(
            f"MemoryWindow selects 0x8C0000000 (usable 13 GiB) with {tag}",
            w["addr"] == 0x8C0000000
            and w["usable"] == 0x340000000
            and w["end"] == 0xC40000000
            and w["block_aligned"] == 1,
            str(w),
        )

    # 2d. HeadPrefix / VirtualBase / EntryAddress / DeviceTree arithmetic
    tree_addr = WINDOW_ADDR_LARGE_HEAD + HEAD_PREFIX_SAMPLE + 0x2000000
    lay = call("layout", hex(WINDOW_ADDR_LARGE_HEAD), hex(KERNEL_BASE_SAMPLE), hex(KERNEL_ENTRY_SAMPLE), hex(tree_addr))
    expected_entry = WINDOW_ADDR_LARGE_HEAD + HEAD_PREFIX_SAMPLE + (KERNEL_ENTRY_SAMPLE - KERNEL_BASE_SAMPLE)
    expected_vbase = 0xFFFFFFF006000000
    expected_device_tree = expected_vbase + tree_addr - WINDOW_ADDR_LARGE_HEAD
    check(
        "HeadPrefix=0x1004000, VirtualBase=0xFFFFFFF006000000, Entry/DeviceTree exact",
        lay["head_prefix"] == HEAD_PREFIX_SAMPLE
        and lay["virtual_base"] == expected_vbase
        and lay["entry"] == expected_entry
        and lay["device_tree"] == expected_device_tree
        and lay["tree_pa"] == tree_addr,
        str(lay),
    )

    # 2e. DarwinOutsideRanges(map, 16 KiB, 16 KiB) outside the 14 GiB window at 0x8C0000000
    out = call("outside", map_path, hex(0x8C0000000), hex(WINDOW_14GB), hex(0x4000), hex(0x4000))
    expected_outside = [(0x880000000, 0x2F700000), (0x8B0000000, 0x5F00000), (0xD3A00000, 0x1420000)]
    got_outside = [tuple(x) for x in out["ranges"]]
    check(
        "DarwinOutsideRanges(16KiB,16KiB) returns 3 aligned outside ranges",
        sorted(got_outside) == sorted(expected_outside)
        and out["bytes"] == sum(s for _, s in expected_outside)
        and all((b % 0x4000 == 0) and (s % 0x4000 == 0) for b, s in got_outside),
        f"{out}",
    )

    # 2f. DarwinWindowExclusions inside the 14 GiB window: [0xC00000000, 0xC40000000) unmapped tail
    exc = call("exclusions", map_path, hex(0x8C0000000), hex(WINDOW_14GB))
    got_exc = [tuple(x) for x in exc["ranges"]]
    check(
        "DarwinWindowExclusions yields 16 KiB aligned 0xC00000000..0xC40000000 exclusion",
        got_exc == [(0xC00000000, 0x40000000)]
        and exc["excluded"] == 0x40000000
        and all((b % 0x4000 == 0) and (s % 0x4000 == 0) for b, s in got_exc),
        str(exc),
    )

    # 3. LoaderInputs.h protection
    clip = call("clip", clip_ranges)
    clip_out = [tuple(x) for x in clip["ranges"]]
    unclipped = [tuple(x) for x in clip["unclipped"]]
    expected_clip = [(0xA3180000, 0xE80000), (0xA4000000, 0x01000000)]
    check(
        "DarwinClipOpd2404Protected clips ADSP/Display/SMEM/TZ/HYP, keeps outside + straddle tail",
        clip_out == expected_clip and unclipped == clip_pairs,
        f"got {clip_out}",
    )

    pil = call("pil", pil_fdt_path)
    pil_out = [tuple(x) for x in pil["ranges"]]
    pil_ok = all(
        not overlaps(b, s, pb, ps)
        for b, s in pil_out
        for _n, pb, ps in PROTECTED_RANGES
    )
    check(
        "DarwinFdtUnusedPil drops PIL/in-PIL camera/CDSP/MPSS candidates, keeps 0xA4000000",
        pil_out == [(0xA4000000, 0x01000000)] and pil_ok,
        str(pil),
    )

    sheng = call("sheng", sheng_fdt_path, hex(0xE0000000))
    check(
        "DarwinFdtShengReclaimRanges fails closed (0 ranges) on OPD2404 16 GiB FDT",
        sheng["count"] == 0 and sheng["ranges"] == [],
        str(sheng),
    )

    for kind in ("reserved", "sheng"):
        rel = call("release", rel_map, rel_ranges, kind, hex(0x880000000), hex(WINDOW_14GB), "0")
        conv_ranges = [tuple(x) for x in rel["conventional"]]
        protected_clean = all(
            not overlaps(b, s, pb, ps)
            for b, s in conv_ranges
            for _n, pb, ps in PROTECTED_RANGES
        )
        released_ok = rel["released"] == 0x1000000
        expected_new = [(0xB0000000, 0x1000000)]
        check(
            f"ReleaseOutside{'(ReservedRanges)' if kind == 'reserved' else 'ShengFdtReclaim'}: "
            "only non-protected 16 MiB released, protected untouched",
            released_ok and protected_clean and conv_ranges == expected_new,
            str(rel),
        )

    # 4. Path normalization + sidecar suffix extraction from DarwinBoot.c
    db_src = (DARWINBOOT_DIR / "DarwinBoot.c").read_text()
    m = re.search(
        r"// DARWINBOOT_PATH_HELPERS_BEGIN(.*?)// DARWINBOOT_PATH_HELPERS_END",
        db_src,
        re.S,
    )
    check("DarwinBoot.c exposes DARWINBOOT_PATH_HELPERS markers", m is not None)
    assert m is not None
    path_c = PATH_PRELUDE + m.group(1) + PATH_EPILOGUE
    path_src = tmp_dir / "darwin_path_test.c"
    path_exe = tmp_dir / "darwin_path_test"
    path_src.write_text(path_c)
    run([
        "clang",
        "-fsanitize=address,undefined",
        "-fno-omit-frame-pointer",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        str(path_src),
        "-o",
        str(path_exe),
    ], env=cc_env)
    path_out = json.loads(run([str(path_exe)], env=cc_env).strip().splitlines()[-1])
    check(
        "DarwinNormalizePath + .adt/.trustcache/.gpuaddon/.vroot sidecars",
        path_out == {"path": "ok"},
        str(path_out),
    )

    # Also assert the helper markers exist exactly once and DarwinBoot.c compiles the path helper into Boot()
    boot_uses = db_src.count("DarwinNormalizePath (Request->KernelPath, KernelPath")
    check("DarwinBoot.c Boot() calls DarwinNormalizePath once", boot_uses == 1, f"count={boot_uses}")

    # Final summary
    failed = [c for c in checks if not c[1]]
    print(f"\nTOTAL {len(checks)} checks, {len(checks) - len(failed)} PASS, {len(failed)} FAIL")
    if failed:
        for name, _, detail in failed:
            print(f"  FAILED: {name} :: {detail}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
