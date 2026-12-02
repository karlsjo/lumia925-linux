#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# Keyword strings in the Windows PEP driver (ASCII + UTF-16LE).
# pepstrings.sh [first_line] [last_line]   (window into the sorted, filtered list)
F=$REPO/re/win-power/QCpep8960.sys
A=${1:-1}; B=${2:-150}
{ strings -n 5 "$F"; strings -n 5 -el "$F"; } |
    grep -iE "saw|spm|collapse|retention|wfi|scm|tz|warm|boot_addr|pxo|xo_shut|vdd_min|sleep|lpm|krait|l2|acpu|hfpll|avs|pce|idle|sequence|pmic_data|vctl|rpm" |
    grep -vE "^/pmic/device|IOCTL_PM_ADC|ICBID_" |
    grep -E "[a-zA-Z]{4}" |
    sort -u | sed -n "${A},${B}p"
