#!/bin/bash
# strctx.sh WORD... -> strings (with file offsets) of QCpep8960.sys containing any WORD (case-insensitive)
F=/mnt/c/Users/karls/Lumia925/re/win-power/QCpep8960.sys
re=$(IFS='|'; echo "$*")
{ strings -n 4 -t x "$F"; strings -n 4 -t x -el "$F" | sed 's/^/W /'; } | grep -iE "$re"
