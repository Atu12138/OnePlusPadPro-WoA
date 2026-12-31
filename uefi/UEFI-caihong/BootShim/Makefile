# SPDX-License-Identifier: MIT
# Build standalone BootShim.Dualboot.bin for OnePlus Pad Pro
# (caihong / Qualcomm SM8650 / OPD2404)
#
# Defaults are hardware-verified for OPD2404:
#   FD_BASE = 0xA7100000, FD_SIZE = 0x00400000 (4 MiB SILICIUM_UEFI.fd)
#
# Toolchain support:
#   * macOS Homebrew LLVM  (/opt/homebrew/opt/llvm/bin/clang --target=aarch64-none-elf,
#                           ld.lld, llvm-objcopy, llvm-objdump, llvm-size)
#   * Linux aarch64-linux-gnu-gcc (override CROSS_COMPILE if needed)
#   * Any toolchain can be overridden explicitly via AARCH64_CC/AARCH64_LD/... .

FD_BASE ?= 0xA7100000
FD_SIZE ?= 0x00400000
MAX_SHIM_BYTES := 4096

UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S),Darwin)
  LLVM_BIN := $(firstword $(wildcard /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin))
  ifneq ($(LLVM_BIN),)
    AARCH64_CC      ?= $(LLVM_BIN)/clang
    AARCH64_LD      ?= $(firstword $(wildcard /opt/homebrew/opt/lld/bin/ld.lld /opt/homebrew/bin/ld.lld $(LLVM_BIN)/ld.lld /usr/local/opt/lld/bin/ld.lld /usr/local/bin/ld.lld) ld.lld)
    AARCH64_OBJCOPY ?= $(LLVM_BIN)/llvm-objcopy
    AARCH64_OBJDUMP ?= $(LLVM_BIN)/llvm-objdump
    AARCH64_SIZE    ?= $(LLVM_BIN)/llvm-size
  else
    AARCH64_CC      ?= clang
    AARCH64_LD      ?= ld.lld
    AARCH64_OBJCOPY ?= llvm-objcopy
    AARCH64_OBJDUMP ?= llvm-objdump
    AARCH64_SIZE    ?= llvm-size
  endif
  CC_TARGET_FLAGS ?= --target=aarch64-none-elf
else
  CROSS_COMPILE   ?= aarch64-linux-gnu-
  AARCH64_CC      ?= $(CROSS_COMPILE)gcc
  AARCH64_LD      ?= $(CROSS_COMPILE)ld
  AARCH64_OBJCOPY ?= $(CROSS_COMPILE)objcopy
  AARCH64_OBJDUMP ?= $(CROSS_COMPILE)objdump
  AARCH64_SIZE    ?= $(CROSS_COMPILE)size
  CC_TARGET_FLAGS ?=
endif

ASFLAGS := $(CC_TARGET_FLAGS) -DFD_BASE=$(FD_BASE) -DFD_SIZE=$(FD_SIZE)
LDFLAGS := -Ttext=0x0 -e _Head --build-id=none
# ld.lld defaults its ELF image base to 0x200000; GNU ld does not need this.
LD_IS_LLD := $(shell $(AARCH64_LD) --version 2>/dev/null | grep -qi lld && echo 1 || echo 0)
ifeq ($(LD_IS_LLD),1)
LDFLAGS += --image-base=0
endif

.PHONY: all clean dump size

all: BootShim.Dualboot.bin

BootShim.Dualboot.o: BootShim.Dualboot.S
	$(AARCH64_CC) $(ASFLAGS) -c -o $@ $<

BootShim.Dualboot.elf: BootShim.Dualboot.o
	$(AARCH64_LD) $(LDFLAGS) -o $@ $<

BootShim.Dualboot.bin: BootShim.Dualboot.elf
	$(AARCH64_OBJCOPY) -O binary $< $@
	@sz=$$(wc -c < $@ | tr -d ' '); \
	if [ "$$sz" -gt $(MAX_SHIM_BYTES) ]; then \
	  echo "ERROR: $@ is $$sz bytes (> $(MAX_SHIM_BYTES) bytes ARM64 Image header budget)" >&2; \
	  exit 1; \
	fi; \
	echo "$@: $$sz bytes (<= $(MAX_SHIM_BYTES) OK; FD_BASE=$(FD_BASE) FD_SIZE=$(FD_SIZE))"

dump: BootShim.Dualboot.elf
	$(AARCH64_OBJDUMP) -d -s $<

size: BootShim.Dualboot.elf
	$(AARCH64_SIZE) $<

clean:
	rm -f BootShim.Dualboot.o BootShim.Dualboot.elf BootShim.Dualboot.bin
