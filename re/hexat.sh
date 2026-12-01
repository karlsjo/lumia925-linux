#!/bin/bash
# hexat.sh OFFSET LEN  -> hexdump of QCpep8960.sys at a file offset
F=/mnt/c/Users/karls/Lumia925/re/win-power/QCpep8960.sys
xxd -s $1 -l $2 -g 1 "$F"
