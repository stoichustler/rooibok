#!/usr/bin/env bash
# Flash Rooibok RK images with host rkdeveloptool (Maskrom / Loader rockusb).
#
#   make flash BOARD=zero3w
#   make flash BOARD=kedge2
#
# Boot images:
#   SPL loader        — Maskrom `db` only (not a GPT slot)
#   lk.img            — GPT `uboot`        TFA BL31 + host LK BL33 FIT
#   rooibok.img       — GPT `rooibok`      host FIT (boot-shim + fuchsia.zbi)
#   lk-uos.img        — GPT `lk-uos`        UOS guest LK vboot
#   rooibok-uos.img   — GPT `rooibok-uos`   UOS FIT
#   lk-aibox.img      — GPT `lk-aibox`      AIBox-OS guest LK vboot
#   rooibok-aibox.img — GPT `rooibok-aibox` AIBox-OS FIT
set -euo pipefail

BOARDS="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$BOARDS/../.." && pwd)"
BOARD="${BOARD:-zero3w}"
TOOL="${TOOL:-$(command -v rkdeveloptool || true)}"
FLASH_GPT="${FLASH_GPT:-1}"
FLASH_RESET="${FLASH_RESET:-0}"
FLASH_LK="${FLASH_LK:-1}"
FLASH_ROOIBOK="${FLASH_ROOIBOK:-${FLASH_KERNEL:-1}}"
FLASH_UOS="${FLASH_UOS:-${FLASH_SOS:-1}}"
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
    FLASH_PPT="${FLASH_PPT:-1}"
    DB_SLEEP="${DB_SLEEP:-2}"
    ;;
  kedge2)
    RK_LOADER="${RK_LOADER:-$BOARDS/kedge2/rk3588_spl_loader.bin}"
    PARAM="${PARAM:-$BOARDS/kedge2/rk3588-parameter.txt}"
    FLASH_PPT="${FLASH_PPT:-0}"
    DB_SLEEP="${DB_SLEEP:-5}"
    ;;
  *) echo "error: BOARD=$BOARD is not zero3w or kedge2" >&2; exit 1 ;;
esac
OUTDIR="${OUTDIR:-$ROOT/out/${BOARD}/lk}"
ROOIBOK="${ROOIBOK:-$ROOT/out/${BOARD}/rooibok.img}"
LK_UOS="${LK_UOS:-$OUTDIR/lk-uos.img}"
ROOIBOK_UOS="${ROOIBOK_UOS:-$ROOT/out/${BOARD}/uos/rooibok-uos.img}"
LK_AIBOX="${LK_AIBOX:-$OUTDIR/lk-aibox.img}"
ROOIBOK_AIBOX="${ROOIBOK_AIBOX:-$ROOT/out/${BOARD}/aibox/rooibok-aibox.img}"

if [ "$(id -u)" -ne 0 ] && [ "$FLASH_SUDO" = "1" ]; then
  exec sudo --preserve-env=PATH,BOARD,TOOL,RK_LOADER,OUTDIR,PARAM,ROOIBOK,KERNEL,LK_UOS,ROOIBOK_UOS,LK_AIBOX,ROOIBOK_AIBOX,FLASH_GPT,FLASH_RESET,FLASH_LK,FLASH_ROOIBOK,FLASH_KERNEL,FLASH_UOS,FLASH_SOS,FLASH_AIBOX,FLASH_FVM,FLASH_STORAGE,FLASH_UBOOT \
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
echo "    ROOIBOK       $ROOIBOK"
echo "    LK-UOS        $LK_UOS"
echo "    ROOIBOK-UOS   $ROOIBOK_UOS"
echo "    LK-AIBOX      $LK_AIBOX"
echo "    ROOIBOK-AIBOX $ROOIBOK_AIBOX"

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
LBA_ROOIBOK=0x8000
LBA_LK_UOS=0x48000
LBA_ROOIBOK_UOS=0x4a000
LBA_LK_AIBOX=0x6a000
LBA_ROOIBOK_AIBOX=0x6c000
LBA_FVM=0x8c000

if [ "$FLASH_LK" = "1" ]; then
  [ -f "$LK_IMG" ] || die "missing $LK_IMG (make lk BOARD=$BOARD)"
  echo "==> write uboot  LBA ${LBA_UBOOT}  $LK_IMG"
  rk wl ${LBA_UBOOT} "$LK_IMG"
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

flash_named "$FLASH_ROOIBOK" "$LBA_ROOIBOK"        "$ROOIBOK"        "rooibok"
flash_named "$FLASH_UOS"     "$LBA_LK_UOS"         "$LK_UOS"         "lk-uos"
flash_named "$FLASH_UOS"   "$LBA_ROOIBOK_UOS"    "$ROOIBOK_UOS"    "rooibok-uos"
flash_named "$FLASH_AIBOX" "$LBA_LK_AIBOX"      "$LK_AIBOX"      "lk-aibox"
flash_named "$FLASH_AIBOX" "$LBA_ROOIBOK_AIBOX"  "$ROOIBOK_AIBOX"  "rooibok-aibox"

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
  uboot         LBA 0x4000   lk.img            TFA+host LK FIT
  rooibok       LBA 0x8000   rooibok.img       host FIT
  lk-uos        LBA 0x48000  lk-uos.img        UOS LK vboot
  rooibok-uos   LBA 0x4a000  rooibok-uos.img   UOS FIT
  lk-aibox      LBA 0x6a000  lk-aibox.img      AIBox-OS LK vboot
  rooibok-aibox LBA 0x6c000  rooibok-aibox.img AIBox-OS FIT
  fvm           LBA 0x8c000  grow

Serial: picocom -b 1500000 /dev/ttyUSB0

EOF

if [ "$FLASH_RESET" = "1" ]; then
  echo "==> reset device"
  rk rd
fi
