#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# hexat.sh OFFSET LEN  -> hexdump of QCpep8960.sys at a file offset
F=$REPO/re/win-power/QCpep8960.sys
xxd -s $1 -l $2 -g 1 "$F"
