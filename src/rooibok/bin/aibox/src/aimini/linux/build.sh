#!/usr/bin/env bash
# Build aimini (static aarch64).
#
#   ./build.sh
#   ./build.sh --clang /path/to/clang-llvm
#   ./build.sh --clang /path/to/bin/clang
#   ./build.sh --gcc /path/to/aarch64-linux-gnu-gcc
#   ./build.sh --gcc /usr
#   ./build.sh --rootfs /path/to/minirootfs
#
# Output: $OUT/aimini (default: ./out/aimini)
# Optional: --rootfs / ROOTFS. Skip install if missing.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
OUT="${OUT:-${ROOT}/out}"
SRC="${ROOT}/aimini.c"
DST="${OUT}/aimini"
TARGET=aarch64-linux-gnu

die() { echo "error: $*" >&2; exit 1; }

usage() {
	cat <<EOF
Usage: $(basename "$0") [--clang PATH | --gcc PATH] [--rootfs PATH]

  --clang PATH    clang binary, or toolchain dir (bin/clang)
  --gcc PATH      gcc binary, or toolchain dir (bin/gcc or
                  aarch64-linux-gnu-gcc)
  --rootfs PATH   install into minirootfs (usr/bin, etc)

Without compiler flags, uses aarch64-linux-gnu-gcc from PATH if present.

Output: \$OUT/aimini (default: ${ROOT}/out)
EOF
}

# Set CC from KIND (clang|gcc) and PATH (file or directory).
resolve_cc() {
	local kind="$1" p="$2" cand
	test -n "${p}" || die "--${kind} needs a path"
	if test -x "${p}" && test -f "${p}"; then
		CC="${p}"
		return
	fi
	test -d "${p}" || die "--${kind} ${p}: not a file or directory"
	if test "${kind}" = clang; then
		for cand in "${p}/bin/clang" "${p}/clang"; do
			if test -x "${cand}"; then
				CC="${cand}"
				return
			fi
		done
		die "--clang ${p}: no clang (tried bin/clang, clang)"
	fi
	for cand in \
		"${p}/bin/aarch64-linux-gnu-gcc" \
		"${p}/aarch64-linux-gnu-gcc" \
		"${p}/bin/gcc" \
		"${p}/gcc"; do
		if test -x "${cand}"; then
			CC="${cand}"
			return
		fi
	done
	die "--gcc ${p}: no gcc (tried bin/aarch64-linux-gnu-gcc, aarch64-linux-gnu-gcc, bin/gcc, gcc)"
}

KIND=""
TOOLPATH=""
ROOTFS="${ROOTFS:-}"

while test $# -gt 0; do
	case "$1" in
	-h|--help)
		usage
		exit 0
		;;
	--clang)
		test -z "${KIND}" || die "use only one of --clang / --gcc"
		test $# -ge 2 || die "--clang needs a path"
		KIND=clang
		TOOLPATH="$2"
		shift 2
		;;
	--gcc)
		test -z "${KIND}" || die "use only one of --clang / --gcc"
		test $# -ge 2 || die "--gcc needs a path"
		KIND=gcc
		TOOLPATH="$2"
		shift 2
		;;
	--rootfs)
		test $# -ge 2 || die "--rootfs needs a path"
		ROOTFS="$2"
		shift 2
		;;
	*)
		die "unknown arg: $1
$(usage)"
		;;
	esac
done

test -f "${SRC}" || die "missing ${SRC}"
mkdir -p "${OUT}"

CC=""
CFLAGS="-static -O2 -Wall -Wextra -fno-plt"
STRIP=""

if test -n "${KIND}"; then
	resolve_cc "${KIND}" "${TOOLPATH}"
	bindir="$(dirname "${CC}")"
	export PATH="${bindir}:${PATH}"
	if test "${KIND}" = clang; then
		CFLAGS="${CFLAGS} --target=${TARGET} -fuse-ld=lld"
		if test -x "${bindir}/llvm-strip"; then
			STRIP="${bindir}/llvm-strip"
		fi
	else
		base="$(basename "${CC}")"
		prefix="${base%-gcc}"
		if test "${prefix}" != "${base}" && test -x "${bindir}/${prefix}-strip"; then
			STRIP="${bindir}/${prefix}-strip"
		elif test -x "${bindir}/strip"; then
			STRIP="${bindir}/strip"
		fi
	fi
	echo "==> compiler: ${CC}"
elif command -v aarch64-linux-gnu-gcc >/dev/null; then
	CC="$(command -v aarch64-linux-gnu-gcc)"
	echo "==> compiler: ${CC}"
else
	die "need --clang PATH, --gcc PATH, or aarch64-linux-gnu-gcc in PATH"
fi

echo "==> ${SRC}"
"${CC}" ${CFLAGS} -o "${DST}" "${SRC}"
if test -n "${STRIP}"; then
	"${STRIP}" --strip-unneeded "${DST}" || true
elif command -v aarch64-linux-gnu-strip >/dev/null; then
	aarch64-linux-gnu-strip --strip-unneeded "${DST}" || true
elif command -v llvm-strip >/dev/null; then
	llvm-strip --strip-unneeded "${DST}" || true
fi
file "${DST}" || true
ls -l "${DST}"

# linux-kedge2 layout: aimini sits next to minirootfs. This backup does not.
if test -n "${ROOTFS}"; then
	test -d "${ROOTFS}" || die "--rootfs ${ROOTFS}: not a directory"
else
	if test -d "${ROOT}/../minirootfs"; then
		ROOTFS="$(cd "${ROOT}/.." && pwd)/minirootfs"
	elif test -d "${ROOT}/../../minirootfs"; then
		ROOTFS="$(cd "${ROOT}/../.." && pwd)/minirootfs"
	fi
fi
if test -n "${ROOTFS}" && test -d "${ROOTFS}"; then
	mkdir -p "${ROOTFS}/usr/bin" "${ROOTFS}/etc"
	cp -f "${DST}" "${ROOTFS}/usr/bin/aimini"
	chmod 0755 "${ROOTFS}/usr/bin/aimini"
	cp -f "${ROOT}/aimini.cfg" "${ROOTFS}/etc/aimini.cfg"
	chmod 0644 "${ROOTFS}/etc/aimini.cfg"
	mkdir -p "${ROOTFS}/etc/aimini" "${ROOTFS}/var/lib/aimini"
	cp -f "${ROOT}/SOUL.md" "${ROOTFS}/etc/aimini/SOUL.md"
	cp -f "${ROOT}/USER.md" "${ROOTFS}/etc/aimini/USER.md"
	chmod 0644 "${ROOTFS}/etc/aimini/SOUL.md" "${ROOTFS}/etc/aimini/USER.md"
	echo "==> ${ROOTFS}/usr/bin/aimini"
	echo "==> ${ROOTFS}/etc/aimini.cfg"
	echo "==> ${ROOTFS}/etc/aimini/SOUL.md"
else
	echo "==> skip minirootfs (use --rootfs PATH to install)"
fi
echo "==> done ${DST}"
