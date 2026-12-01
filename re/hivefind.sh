#!/bin/sh
# Dump a Windows registry hive to XML and list keys related to audio/ACDB/Tabla.
#   hivefind.sh HIVE [REGEX]
H="$1"; P="${2:-acdb|tabla|audio|qcom2060|achw|adie|codec|slimbus}"
X=/root/$(basename "$H").xml
[ -s "$X" ] || hivexml "$H" > "$X" 2>/dev/null
ls -la "$X"
grep -o '<node name="[^"]*"' "$X" | grep -iE "$P" | sort | uniq -c | head -60
