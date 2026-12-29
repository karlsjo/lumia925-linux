#!/bin/bash
# Install the coulomb-counter battery gauge on the phone and start it (no reboot needed).
# Usage (from C:\Users\karls\karls repo\Lumia925, Git Bash): bash power/deploy-gauge.sh [host]   (default 192.168.0.139)
H=root@${1:-192.168.0.139}
set -e
cd "$(dirname "$0")/.."
ssh $H 'cp /etc/local.d/start.sh /root/start.sh.pre-gauge 2>/dev/null; cp /usr/local/bin/lumia-battery /root/lumia-battery.pre-gauge 2>/dev/null; true'
bash c/deploy.sh "${1:-192.168.0.139}"   # builds + installs lumia-gauge (C) with the other C programs
ssh $H "cat > /usr/local/bin/lumia-battery" < gui/lumia-battery
# start.sh: only overwrite if the phone still has the committed version (no local edits there)
if ssh $H cat /etc/local.d/start.sh | cmp -s - <(git show HEAD:phone/etc/local.d/start.sh); then
    ssh $H "cat > /etc/local.d/start.sh" < phone/etc/local.d/start.sh
else
    echo "WARNING: phone start.sh differs from git HEAD, not replaced (add the lumia-gauge lines by hand)"
fi
ssh $H 'chmod +x /usr/local/bin/lumia-gauge /usr/local/bin/lumia-battery /etc/local.d/start.sh
  for p in /proc/[0-9]*; do case "$(cat $p/cmdline 2>/dev/null | tr "\0" " ")" in
    "/usr/local/bin/lumia-gauge"*|"/usr/bin/python3 /usr/local/bin/lumia-gauge"*) kill ${p#/proc/};; esac; done
  sleep 1; setsid /usr/local/bin/lumia-gauge >> /var/log/lumia-gauge.log 2>&1 < /dev/null &
  sleep 5; tail -5 /var/log/lumia-gauge.log; echo ---; cat /run/lumia-gauge; echo ---; /usr/local/bin/lumia-battery'
