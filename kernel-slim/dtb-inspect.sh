REPO=${REPO:-$(cd "$(dirname "$0")/.." && pwd)}   # repo root, from this script's location
cd $REPO/kernel-slim
dtc -q -I dtb -O dts -o /root/lumia925-current.dts lumia925-current.dtb
sed -n '/cpus {/,/^\t};/p' /root/lumia925-current.dts
grep -n "idle-states\|saw\|phandle = <0x5[0-9a-f]>\|phandle = <0x[6-9a-f][0-9a-f]>" /root/lumia925-current.dts | head
grep -o "phandle = <0x[0-9a-f]*>" /root/lumia925-current.dts | sed 's/.*<//;s/>//' | sort | tail -3
grep -n "qcom,scm\|scm {" /root/lumia925-current.dts | head -3
