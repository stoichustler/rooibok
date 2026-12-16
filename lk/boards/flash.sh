#!/usr/bin/env bash
# Flash Rooibok RK images with host rkdeveloptool (Maskrom / Loader rockusb).
#
#   make flash BOARD=zero3w
#   make flash BOARD=kedge2
#
# Boot images:
#   SPL loader      — Maskrom `db` only (not a GPT slot)
#   lk.img          — GPT `uboot`        TFA BL31 + LK BL33 FIT
#   kernel          — GPT `kernel`       ARM64 Image (boot-shim, or combo)
#   lk-sos.img      — GPT `lk-sos`       SOS guest LK vboot
#   clout-sos.img   — GPT `clout-sos`    SOS FIT
#   lk-aibox.img    — GPT `lk-aibox`     aibox guest LK vboot
#   clout-aibox.img — GPT `clout-aibox`  aibox FIT
set -euo pipefail

BOARDS="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$BOARDS/../.." && pwd)"
BOARD="${BOARD:-zero3w}"
TOOL="${TOOL:-$(command -v rkdeveloptool || true)}"
FLASH_GPT="${FLASH_GPT:-1}"
FLASH_RESET="${FLASH_RESET:-0}"
FLASH_LK="${FLASH_LK:-1}"
FLASH_KERNEL="${FLASH_KERNEL:-1}"
FLASH_SOS="${FLASH_SOS:-1}"
FLASH_AIBOX="${FLASH_AIBOX:-1}"
FLASH_FVM="${FLASH_FVM:-0}"
FLASH_STORAGE="${FLASH_STORAGE:-}"
FLASH_SUDO="${FLASH_SUDO:-1}"
FLASH_UBOOT="${FLASH_UBOOT:-}"
FLASH_PPT="${FLASH_PPT:-}"

case "$BOARD" in
  zero3w)
    RK_LOADER="${RK_LOADER:-$BOARDS/zero3w/rk356x_spl_loader.bin}"
    PARAM="${PARAM:-$BOARDS/zero3w/rk3566-parameter.txt}"
    KERNEL="${KERNEL:-$ROOT/out/${BOARD}/obj/build/images/fuchsia/product_bundle/system_a/linux-arm64-boot-shim.bin}"
    FLASH_PPT="${FLASH_PPT:-1}"
    DB_SLEEP="${DB_SLEEP:-2}"
    ;;
  kedge2)
    RK_LOADER="${RK_LOADER:-$BOARDS/kedge2/rk3588_spl_loader.bin}"
    PARAM="${PARAM:-$BOARDS/kedge2/rk3588-parameter.txt}"
    KERNEL="${KERNEL:-$ROOT/out/${BOARD}/obj/build/images/fuchsia/product_bundle/system_a/linux-arm64-boot-shim.bin}"
    FLASH_PPT="${FLASH_PPT:-0}"
    DB_SLEEP="${DB_SLEEP:-5}"
    ;;
  *) echo "error: BOARD=$BOARD is not zero3w or kedge2" >&2; exit 1 ;;
esac
OUTDIR="${OUTDIR:-$ROOT/out/${BOARD}/lk}"
LK_SOS="${LK_SOS:-$OUTDIR/lk-sos.img}"
CLOUT_SOS="${CLOUT_SOS:-$ROOT/out/${BOARD}/sos/clout-sos.img}"
LK_AIBOX="${LK_AIBOX:-$OUTDIR/lk-aibox.img}"
CLOUT_AIBOX="${CLOUT_AIBOX:-$ROOT/out/${BOARD}/sos/clout-aibox.img}"

if [ "$(id -u)" -ne 0 ] && [ "$FLASH_SUDO" = "1" ]; then
  exec sudo --preserve-env=PATH,BOARD,TOOL,RK_LOADER,OUTDIR,PARAM,KERNEL,LK_SOS,CLOUT_SOS,LK_AIBOX,CLOUT_AIBOX,FLASH_GPT,FLASH_RESET,FLASH_LK,FLASH_KERNEL,FLASH_SOS,FLASH_AIBOX,FLASH_FVM,FLASH_STORAGE,FLASH_UBOOT \
    "$0" "$@"
fi

die() { echo "error: $*" >&2; exit 1; }

if [ -z "$TOOL" ]; then
  TOOL="$(command -v rkdeveloptool || true)"
fi
if [ -z "$TOOL" ] || [ ! -x "$TOOL" ]; then
  die "rkdeveloptool not found. Install: apt install rkdeveloptool
       or build https://github.com/rockchip-linux/rkdeveloptool"
fi
[ -f "$PARAM" ] || die "GPT parameter not found: $PARAM"
[ -f "$RK_LOADER" ] || die "SPL loader not found: $RK_LOADER"

LK_IMG="${FLASH_UBOOT:-$OUTDIR/lk.img}"

rk() { "$TOOL" "$@"; }

echo "==> rkdeveloptool  ($TOOL)"
echo "    BOARD   $BOARD"
echo "    PARAM   $PARAM"
echo "    LOADER  $RK_LOADER"
echo "    LK      $LK_IMG"
echo "    KERNEL     $KERNEL"
echo "    LK-SOS     $LK_SOS"
echo "    CLOUT-SOS  $CLOUT_SOS"
echo "    LK-AIBOX   $LK_AIBOX"
echo "    CLOUT-AIBOX $CLOUT_AIBOX"

ld_out="$(rk ld 2>/dev/null || true)"
echo "$ld_out"
echo "$ld_out" | grep -qiE 'Maskrom|Loader' || \
  die "no rockusb device. Hold MASKROM, plug USB, then retry."

if echo "$ld_out" | grep -qi Maskrom; then
  echo "==> download boot loader"
  echo "    Maskrom db sends DDR+usbplug, then waits for the SoC to re-enumerate as Loader."
  echo "    If this sits on 'Downloading bootloader...' the .bin is not a packed RK MiniLoader"
  echo "    for this chip (rk3588 vs rk356x), or USB never sees the Loader pid."
  # rkdeveloptool db has no progress and no timeout; a wrong loader waits forever.
  if command -v timeout >/dev/null; then
    timeout --foreground 45 "$TOOL" db "$RK_LOADER" || \
      die "db timed out after 45s. Check $RK_LOADER (rkdeveloptool unpack) and USB cable."
  else
    rk db "$RK_LOADER"
  fi
  sleep "${DB_SLEEP:-2}"
  rk ld || true
fi

if [ -n "$FLASH_STORAGE" ]; then
  echo "==> change storage  $FLASH_STORAGE  (1=EMMC 2=SD 9=SPINOR)"
  rk cs "$FLASH_STORAGE"
fi

if [ "$FLASH_GPT" = "1" ]; then
  echo "==> write GPT  $PARAM"
  rk gpt "$PARAM"
  sleep 1
fi

# Named partitions (wlx/ppt) query the live GPT. RK3588 usbplug often
# never returns from that; write the known LBAs from parameter.txt instead.
LBA_UBOOT=0x4000
LBA_KERNEL=0x8000
LBA_LK_SOS=0x48000
LBA_CLOUT_SOS=0x4a000
LBA_LK_AIBOX=0x6a000
LBA_CLOUT_AIBOX=0x6c000
LBA_FVM=0x8c000

if [ "$FLASH_LK" = "1" ]; then
  [ -f "$LK_IMG" ] || die "missing $LK_IMG (make lk BOARD=$BOARD)"
  echo "==> write uboot  LBA ${LBA_UBOOT}  $LK_IMG"
  rk wl ${LBA_UBOOT} "$LK_IMG"
fi

if [ "$FLASH_KERNEL" = "1" ]; then
  if [ ! -f "$KERNEL" ]; then
    echo "==> skip kernel  missing $KERNEL"
  else
    echo "==> write kernel  LBA ${LBA_KERNEL}  $KERNEL"
    rk wl ${LBA_KERNEL} "$KERNEL"
  fi
fi

flash_named() {
  local flag="$1" lba="$2" img="$3" slot="$4"
  if [ "$flag" != "1" ]; then
    return 0
  fi
  if [ ! -f "$img" ]; then
    echo "==> skip $slot  missing $img"
    return 0
  fi
  echo "==> write $slot  LBA ${lba}  $img"
  rk wl ${lba} "$img"
}

flash_named "$FLASH_SOS"   "$LBA_LK_SOS"      "$LK_SOS"      "lk-sos"
flash_named "$FLASH_SOS"   "$LBA_CLOUT_SOS"   "$CLOUT_SOS"   "clout-sos"
flash_named "$FLASH_AIBOX" "$LBA_LK_AIBOX"    "$LK_AIBOX"    "lk-aibox"
flash_named "$FLASH_AIBOX" "$LBA_CLOUT_AIBOX" "$CLOUT_AIBOX" "clout-aibox"

if [ "$FLASH_FVM" = "1" ]; then
  fvm=""
  for cand in "$OUTDIR/fvm.blk" "$OUTDIR/fvm.sparse.blk" "$ROOT/out/${BOARD}/fvm.blk"; do
    [ -f "$cand" ] && fvm="$cand" && break
  done
  [ -n "$fvm" ] || die "FLASH_FVM=1 but no fvm*.blk"
  echo "==> write fvm  LBA ${LBA_FVM}  $fvm"
  rk wl ${LBA_FVM} "$fvm"
fi

if [ "$FLASH_PPT" = "1" ]; then
  echo "==> partition table"
  rk ppt || true
else
  echo "==> skip ppt (FLASH_PPT=0; RK3588 usbplug hangs on gpt query)"
fi

cat <<EOF

GPT slots (512-byte sectors):
  uboot       LBA 0x4000   lk.img          TFA+LK FIT
  kernel      LBA 0x8000   kernel          ARM64 Image
  lk-sos      LBA 0x48000  lk-sos.img      SOS LK vboot
  clout-sos   LBA 0x4a000  clout-sos.img   SOS FIT
  lk-aibox    LBA 0x6a000  lk-aibox.img    aibox LK vboot
  clout-aibox LBA 0x6c000  clout-aibox.img aibox FIT
  fvm         LBA 0x8c000  grow

Serial: picocom -b 1500000 /dev/ttyUSB0

EOF

if [ "$FLASH_RESET" = "1" ]; then
  echo "==> reset device"
  rk rd
fi
