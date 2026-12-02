#!/bin/bash
REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
# qcpepreg.sh 'Path\To\Key' ...  -> subkeys and values of keys in the phone's SYSTEM hive
# (default: the qcpep service keys)
H=$REPO/re/hives/SYSTEM
command -v hivexsh >/dev/null || apt-get install -y -qq libhivex-bin >/dev/null
[ $# -gt 0 ] || set -- 'ControlSet001\Services\qcpep' 'ControlSet001\Services\qcpep\PowerSettings' \
                       'ControlSet001\Services\qcpep\Parameters'
for k in "$@"; do
    k=$(printf "%s" "$k" | tr / "\\\\")
    echo "=== $k"; printf 'cd %s\nls\nlsval\n' "$k" | hivexsh "$H" 2>&1 | cut -c1-200
done
