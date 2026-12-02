#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# strrange.sh FROM TO -> all UTF-16LE strings of QCpep8960.sys with file offset in [FROM, TO)
F=$REPO/re/win-power/QCpep8960.sys
strings -n 3 -t x -el "$F" | awk -v a=$(($1)) -v b=$(($2)) '{o=strtonum("0x"$1)} o>=a && o<b'
