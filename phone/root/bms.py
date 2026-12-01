#!/usr/bin/python3
# Lumia 925 battery current from the PM8921 BMS via /sys/kernel/debug/lumia-bms (lumia-bms.ko).
# bms.py [interval_s] [count]. Positive = discharge (sign to be verified). Assumes R_sense 10 mOhm.
import subprocess, sys, time
F = "/sys/kernel/debug/lumia-bms"
RS = 10.0  # mOhm
def sample():
    with open(F) as f:
        p = f.read().split()
    return int(p[1]), int(p[3]), time.monotonic()
def cc_uah(cc):
    return cc * 86.8056 * 55 / 32768 / 3600 * 1000 / RS   # uV*h -> nVh / mOhm = uAh
subprocess.run("lsmod | grep -q lumia_bms || modprobe lumia-bms 2>/dev/null || insmod /lib/modules/$(uname -r)/extra/power/lumia-bms.ko", shell=True)
iv = float(sys.argv[1]) if len(sys.argv) > 1 else 10
n = int(sys.argv[2]) if len(sys.argv) > 2 else 6
cc0, vs, t0 = sample()
print("start cc=%d vsense=%d (%.1f mA)" % (cc0, vs, vs * 5.42535 / RS), flush=True)
for i in range(n):
    time.sleep(iv)
    cc, vs, t = sample()
    ma = (cc_uah(cc) - cc_uah(cc0)) / ((t - t0) / 3600) / 1000
    print("%5.1fs  cc %d  avg %7.1f mA   vsense %7.1f mA" % (t - t0, cc, ma, vs * 5.42535 / RS), flush=True)
    cc0, t0 = cc, t
