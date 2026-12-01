#!/bin/sh
# Lumia 925 audio test: play a 1 kHz tone N times for S seconds each and report errors.
#   playtest.sh [N] [S]
N=${1:-2}; S=${2:-4}
i=1
while [ $i -le $N ]; do
    timeout $S speaker-test -D plughw:0 -c 1 -r 48000 -t sine -f 1000 > /tmp/playtest$i.log 2>&1
    echo "play $i: io-errors=$(grep -c 'I/O error' /tmp/playtest$i.log)"
    sleep 1
    i=$((i + 1))
done
dmesg | grep -E 'Oops|Unable to handle|tabla step|SLIMbus mc' | tail -3
