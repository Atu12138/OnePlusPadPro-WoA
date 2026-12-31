#!/system/bin/sh
# Single-slot 3-in-1 zero-GPT reboot from ColorOS 16 -> Sharky Boot Menu (default Windows 11).
# Clears PMK8550 SDAM2 (spmi_sdam7 offset 0x70..0x73) to 0x00000000 and reboots cleanly.
# ZERO partition/GPT writes.
set -eu
DRY_RUN="${1:-}"
NVMEM="/sys/bus/nvmem/devices/spmi_sdam7/nvmem"

if [ -e "$NVMEM" ]; then
    printf '\0\0\0\0' | dd of="$NVMEM" bs=1 seek=112 count=4 conv=notrunc 2>/dev/null
    READBACK="$(od -An -tx1 -j112 -N4 "$NVMEM" | tr -s ' ' | sed 's/^ //; s/ $//')"
    echo "[boot-win11] SDAM2 0x85:0x70 cleared ($READBACK, zero GPT writes)"
fi

if [ "$DRY_RUN" = "--dry-run" ]; then
    echo "[boot-win11] --dry-run OK"
    exit 0
fi

echo 0 > /sys/kernel/dload/emmc_dload 2>/dev/null || true
sync
svc power reboot
