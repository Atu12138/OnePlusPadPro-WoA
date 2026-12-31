#!/usr/bin/env bash
# SharkyWoA-caihong LAN One-Click Updater (macOS / Linux)
# Verifies local signed drivers and pushes updates to OnePlus Pad Pro (OPD2404)
# running Windows 11 ARM64 over the local Wi-Fi debug service (port 8765).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"

TABLET_IP="${1:-192.168.31.8}"
MODE="${2:-safe-all}"

echo "=== SharkyWoA-caihong LAN Updater ==="
echo "Repo      : $REPO_ROOT"
echo "Tablet IP : $TABLET_IP"
echo "Mode      : $MODE (usage: $0 [IP] [safe-all|status|verify|DriverName,...])"

cd "$REPO_ROOT"

if [[ "$MODE" == "verify" ]]; then
    python3 scripts/build_all_drivers.py --verify-only
    exit 0
fi

if [[ "$MODE" == "status" ]]; then
    python3 scripts/deploy_woa_suite.py --status --ip "$TABLET_IP"
    exit 0
fi

echo "[1/2] Verifying all 13 signed ARM64 drivers..."
python3 scripts/build_all_drivers.py --verify-only

echo "[2/2] Deploying ($MODE) to $TABLET_IP..."
python3 scripts/deploy_woa_suite.py --deploy "$MODE" --ip "$TABLET_IP"
echo "[OK] Deployment finished. Check C:\\WinCaihong logs or reboot if staged."
