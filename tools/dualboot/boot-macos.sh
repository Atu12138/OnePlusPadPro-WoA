#!/system/bin/sh
# Single-slot 3-in-1 zero-GPT direct boot from ColorOS 16 -> macOS 27 (OPD2404).
# Writes one-shot "SHKM" (0x4D4B4853) to PMK8550 SDAM2 (spmi_sdam7 offset 0x70..0x73)
# and reboots cleanly. UEFI consumes and clears "SHKM" before booting macOS 27.
# ZERO partition/GPT writes.
set -eu
DRY_RUN="${1:-}"
NVMEM="/sys/bus/nvmem/devices/spmi_sdam7/nvmem"

if [ ! -e "$NVMEM" ]; then
    echo "ERROR: PMK8550 SDAM2 nvmem not found: $NVMEM" >&2
    exit 1
fi

printf 'SHKM' | dd of="$NVMEM" bs=1 seek=112 count=4 conv=notrunc 2>/dev/null
READBACK="$(od -An -tx1 -j112 -N4 "$NVMEM" | tr -s ' ' | sed 's/^ //; s/ $//')"
if [ "$READBACK" != "53 48 4b 4d" ]; then
    echo "ERROR: SDAM2 verify failed (got '$READBACK', want '53 48 4b 4d')" >&2
    exit 1
fi
echo "[boot-macos] SDAM2 0x85:0x70 = SHKM (53 48 4b 4d) verified (zero GPT writes)"

if [ "$DRY_RUN" = "--dry-run" ]; then
    printf '\0\0\0\0' | dd of="$NVMEM" bs=1 seek=112 count=4 conv=notrunc 2>/dev/null
    echo "[boot-macos] --dry-run OK (cleared SDAM2 back to 00 00 00 00)"
    exit 0
fi

echo 0 > /sys/kernel/dload/emmc_dload 2>/dev/null || true
sync
svc power reboot
