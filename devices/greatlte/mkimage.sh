#!/bin/bash
# Build a flashable Samsung BOOT image (xnu-greatlte.img) for the Galaxy Note8 (SM-N950FD, greatlte, Exynos 8895).
# Unlike starlte/crownlte (which require Silicium UEFI), greatlte uses the bare-metal Exynos 8895 S-Boot shim
# adapted from Floppikrob/ios-galaxy-s8.
#
# Usage:
#   devices/greatlte/mkimage.sh -b <stock_note8_boot.img> [-o xnu-greatlte.img] [-k hakios-kernel] [-r ramdisk|none] [boot-args...]
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
cd "$ROOT"

STOCK_BOOT=""
OUT="$ROOT/xnu-greatlte.img"
KERNEL="$ROOT/hakios-kernel"
RAMDISK=""
if [ -f "$ROOT/userland/hello" ]; then
	RAMDISK="$ROOT/userland/hello"
elif [ -f "$ROOT/prebuilt/userland/hello" ]; then
	RAMDISK="$ROOT/prebuilt/userland/hello"
fi
VERBOSE="-v"

while getopts b:o:k:r:q opt; do
	case "$opt" in
	b) STOCK_BOOT=$OPTARG ;;
	o) OUT=$OPTARG ;;
	k) KERNEL=$OPTARG ;;
	r) RAMDISK=$OPTARG ;;
	q) VERBOSE="" ;;
	*) sed -n '2,9p' "$0"; exit 2 ;;
	esac
done
shift $((OPTIND - 1))

[ "$RAMDISK" = "none" ] && RAMDISK=""
[ -n "$STOCK_BOOT" ] || { echo "mkimage.sh: -b <stock_note8_boot.img> is required (for Samsung BOOT header + DTBH)" >&2; exit 2; }
[ -f "$STOCK_BOOT" ] || { echo "mkimage.sh: stock boot image not found: $STOCK_BOOT" >&2; exit 1; }
[ -f "$KERNEL" ] || { echo "mkimage.sh: kernel not found: $KERNEL (run make greatlte_defconfig && make kernel)" >&2; exit 1; }
if [ -n "$RAMDISK" ] && [ ! -f "$RAMDISK" ]; then
	echo "mkimage.sh: ramdisk not found: $RAMDISK" >&2
	exit 1
fi

ARGS="$*"
if [ -z "$ARGS" ]; then
	grep -q '^CONFIG_DEVICE="greatlte"' .config 2>/dev/null || {
		echo "mkimage.sh: .config is not greatlte: run make greatlte_defconfig first, or pass boot-args" >&2; exit 1;
	}
	ARGS=$(python3 tools/hakios-config.py args)
fi
if [ -n "$RAMDISK" ] && [[ " $ARGS " != *" rd="* ]]; then
	ARGS="rd=md0 $ARGS"
fi
ARGS="loader_platform=greatlte${VERBOSE:+ $VERBOSE} $ARGS"

TMP=$(mktemp -d "${TMPDIR:-/tmp}/greatlte-img.XXXXXX")
trap 'rm -rf "$TMP"' EXIT

echo "mkimage.sh: building Exynos 8895 S-Boot shim..."
"$HERE/shim/build.sh"

echo "mkimage.sh: generating ADT + SWEETXNU payload..."
python3 "$HERE/shim/mkadt_dreamlte.py" "$TMP/adt.bin"
RD_OPT=()
[ -n "$RAMDISK" ] && RD_OPT=(--ramdisk "$RAMDISK")
python3 "$HERE/shim/mkpayload.py" --cmdline "$ARGS" "${RD_OPT[@]}" "$KERNEL" "$TMP/adt.bin" "$TMP/payload.bin"

echo "mkimage.sh: packing $OUT..."
python3 "$HERE/shim/dreamlte_mkboot.py" "$STOCK_BOOT" "$HERE/shim/out/Image" "$TMP/payload.bin" "$OUT"
echo "mkimage.sh: wrote $OUT (boot-args: $ARGS)"
echo "Flash to BOOT in TWRP (back up your stock BOOT, SYSTEM, EFS first!)."
