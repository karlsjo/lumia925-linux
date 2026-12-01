#!/bin/sh
# Measure battery current while gating unused MMCC clock groups (phone unplugged, screen off).
meas() { python3 /root/bms.py 3 5 | awk '/avg/{s+=$5; n++} END{printf "%.1f", s/n}'; }
G="gfx:gmem_axi_clk,gfx2d0_ahb_clk,gfx2d1_ahb_clk,gfx3d_ahb_clk
video:vcodec_axi_clk,vcodec_axi_a_clk,vcodec_axi_b_clk,vcodec_ahb_clk
camera:vfe_axi_clk,vfe_ahb_clk,csi_ahb_clk,vpe_axi_clk,vpe_ahb_clk
jpeg:ijpeg_axi_clk,ijpeg_ahb_clk,jpegd_axi_clk,jpegd_ahb_clk
rot:rot_axi_clk,rot_ahb_clk,tv_enc_ahb_clk"
prev=$(meas); echo "$(date +%T) baseline ${prev} mA"
echo "$G" | while IFS=: read -r g l; do
    python3 /root/mmccgate.py off $(echo $l | tr , ' ') > /dev/null
    sleep 1; now=$(meas)
    echo "$(date +%T) $g off: ${now} mA (delta $(awk "BEGIN{printf \"%+.1f\", $now-$prev}"))"
    prev=$now
done
