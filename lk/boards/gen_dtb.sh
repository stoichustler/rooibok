#!/bin/bash
set -euo pipefail
if [[ $# -lt 2 ]]; then
  echo "usage: gen_dtb.sh <dts> <dtb>" >&2
  exit 1
fi
mkdir -p "$(dirname "$2")"
dtc -q -I dts -O dtb -o "$2" "$1"
