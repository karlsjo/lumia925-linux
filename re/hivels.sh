#!/bin/sh
# List subkeys and values of registry keys in a hive (hivexsh). hivels.sh HIVE 'Path\To\Key' ...
H="$1"; shift
for k in "$@"; do
    echo "=== $k"
    printf 'cd %s\nls\nlsval\n' "$k" | hivexsh "$H" 2>&1 | cut -c1-300
done
