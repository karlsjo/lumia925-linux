#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# strctx.sh WORD... -> strings (with file offsets) of QCpep8960.sys containing any WORD (case-insensitive)
F=$REPO/re/win-power/QCpep8960.sys
re=$(IFS='|'; echo "$*")
{ strings -n 4 -t x "$F"; strings -n 4 -t x -el "$F" | sed 's/^/W /'; } | grep -iE "$re"
