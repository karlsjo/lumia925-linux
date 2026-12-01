// SPDX-License-Identifier: GPL-2.0
/*
 * slimchan: Lumia 925 audio bring-up test. Defines and activates SLIMbus data channels from the
 * manager side for the LPASS Q6 -> WCD9310 playback path, the way the MSM8960 downstream core does
 * in slim_reconfigure_now() (all broadcast, schedule computed by hand for this test):
 *   superframe 1536 slots @ 4 kHz (24.576 MHz, clock gear 10); 48 kHz = 12 segments/superframe
 *   -> interval 128 slots, segment distribution 0xc80 | offset
 *   subframe mode 0x11 = subframe 8 slots, control space 4 -> data slots 4..7 of each subframe
 *   channel k: offset 4 + 8*(k-1), segment length 4 slots (16-bit, isochronous)
 * Tabla sink ports are connected with CONNECT_SINK (logical address of its ported generic device).
 * The Q6 connects its own source ports itself (satellite CONNECT_SRC).
 *   insmod slimchan.ko                 list SLIMbus devices + logical addresses
 *   insmod slimchan.ko go=1 tabla_la=N chans=1,2 ports=16,17
 */
#include <linux/module.h>
#include <linux/slimbus.h>
#include "slimbus.h"

#ifndef SLIM_MSG_MC_NEXT_SUBFRAME_MODE
#define SLIM_MSG_MC_NEXT_SUBFRAME_MODE	0x45	/* SLIMbus spec; not in the mainline header */
#endif

static int go;
module_param(go, int, 0444);
static int tabla_la = -1;
module_param(tabla_la, int, 0444);
static int chans[4] = { 1, 2 };
static int nchans = 2;
module_param_array(chans, int, &nchans, 0444);
static int ports[4] = { 16, 17 };
static int nports = 2;
module_param_array(ports, int, &nports, 0444);
static int subframe = 0x11;
module_param(subframe, int, 0444);
static int src_la = -1;	/* connect source ports src_port.. on this logical address too */
module_param(src_la, int, 0444);
static int src_port = 17;
module_param(src_port, int, 0444);
static int prate = 0x83;	/* like the Q6's DEF_ACT_CHAN and downstream: FL bit + 48 kHz */
module_param(prate, int, 0444);
static int off0 = 4;		/* segment offset of the first channel; next ones +8 (data slots 4..7) */
module_param(off0, int, 0444);

/* WCD9310 slave-port setup through its interface device, as downstream wcd9xxx_cfg_slim_sch_rx():
 *   SB_PGD_RX_PORT_MULTI_CHANNEL_0(port) = 0x180 + 4*port  <- OR of (1 << (port - 10))
 *   SB_PGD_PORT_CFG_BYTE_ADDR(port)      = 0x040 + port    <- watermark 2 << 1 | enable = 5
 * (value elements at 0x800 + register, written to the device with dev_index intf_idx) */
static int intf_cfg;
module_param(intf_cfg, int, 0444);
static int intf_idx;		/* WCD9310 interface device index (217:60:<idx>:0) */
module_param(intf_idx, int, 0444);

static struct slim_controller *ctrl;
static struct slim_device *intf_dev;

static int find_intf(struct device *dev, void *data)
{
	struct slim_device *sd = to_slim_device(dev);

	if (sd->e_addr.manf_id == 0x217 && sd->e_addr.prod_code == 0x60 &&
	    sd->e_addr.dev_index == intf_idx && sd->is_laddr_valid)
		intf_dev = sd;
	return 0;
}

static int list_dev(struct device *dev, void *data)
{
	struct slim_device *sd = to_slim_device(dev);

	pr_info("slimchan: %s e_addr %x:%x:%x:%x laddr %s0x%x\n", dev_name(dev),
		sd->e_addr.manf_id, sd->e_addr.prod_code, sd->e_addr.dev_index,
		sd->e_addr.instance, sd->is_laddr_valid ? "" : "(invalid) ", sd->laddr);
	if (!ctrl)
		ctrl = sd->ctrl;
	return 0;
}

static int bcast(u8 mc, u8 *data, u8 len, const char *what)
{
	struct slim_val_inf msg = { .wbuf = data, .num_bytes = len };
	struct slim_msg_txn txn = {
		.rl = len + 3, .mt = SLIM_MSG_MT_CORE, .mc = mc,
		.dt = SLIM_MSG_DEST_BROADCAST, .la = 0, .msg = len ? &msg : NULL,
	};
	int ret = slim_do_transfer(ctrl, &txn);

	pr_info("slimchan: %-22s %*ph -> %d\n", what, len, data, ret);
	return ret;
}

static int ldest(u8 la, u8 mc, u8 *data, u8 len, const char *what)
{
	struct slim_val_inf msg = { .wbuf = data, .num_bytes = len };
	struct slim_msg_txn txn = {
		.rl = len + 4, .mt = SLIM_MSG_MT_CORE, .mc = mc,
		.dt = SLIM_MSG_DEST_LOGICALADDR, .la = la, .msg = &msg,
	};
	int ret = slim_do_transfer(ctrl, &txn);

	pr_info("slimchan: %-22s la 0x%x %*ph -> %d\n", what, la, len, data, ret);
	return ret;
}

static int __init slimchan_init(void)
{
	u8 w[4];
	int i, n;

	bus_for_each_dev(&slimbus_bus, NULL, NULL, list_dev);
	if (!go)
		return 0;
	if (!ctrl || tabla_la < 0)
		return -EINVAL;
	n = min(nchans, nports);

	if (intf_cfg) {
		u8 mask = 0;

		bus_for_each_dev(&slimbus_bus, NULL, NULL, find_intf);
		if (!intf_dev) {
			pr_err("slimchan: WCD9310 interface device 217:60:%d:0 not found\n", intf_idx);
			return -ENODEV;
		}
		for (i = 0; i < n; i++) {
			int ret;

			mask |= 1 << (ports[i] - 10);
			ret = slim_writeb(intf_dev, 0x800 + 0x180 + 4 * ports[i], mask);
			pr_info("slimchan: intf RX_PORT_MULTI_CHANNEL_0(%d) = 0x%02x -> %d\n",
				ports[i], mask, ret);
			ret = slim_writeb(intf_dev, 0x800 + 0x040 + ports[i], (2 << 1) | 1);
			pr_info("slimchan: intf PORT_CFG_BYTE(%d) = 0x05 -> %d\n", ports[i], ret);
		}
	}

	/* optional source port on another device (e.g. MSM PGD apps port 17) -> first channel */
	if (src_la >= 0) {
		for (i = 0; i < n; i++) {
			w[0] = (src_port + i) & 0x1f;
			w[1] = chans[i];
			ldest(src_la, SLIM_MSG_MC_CONNECT_SOURCE, w, 2, "CONNECT_SOURCE");
		}
	}

	/* Tabla sink ports -> channels (immediate, not part of the reconfiguration sequence) */
	for (i = 0; i < n; i++) {
		w[0] = ports[i] & 0x1f;
		w[1] = chans[i];
		ldest(tabla_la, SLIM_MSG_MC_CONNECT_SINK, w, 2, "CONNECT_SINK");
	}

	bcast(SLIM_MSG_MC_BEGIN_RECONFIGURATION, NULL, 0, "BEGIN_RECONFIGURATION");
	w[0] = subframe;
	bcast(SLIM_MSG_MC_NEXT_SUBFRAME_MODE, w, 1, "NEXT_SUBFRAME_MODE");
	for (i = 0; i < n; i++) {
		w[0] = chans[i];
		w[1] = prate;		/* presence rate: 0x80 frequency-locked | 3 = 48000 Hz */
		w[2] = 0;		/* data format not defined, aux not applicable */
		w[3] = 16 / 4;		/* 16-bit samples in 4-bit slots */
		bcast(SLIM_MSG_MC_NEXT_DEFINE_CONTENT, w, 4, "NEXT_DEFINE_CONTENT");
		bcast(SLIM_MSG_MC_NEXT_ACTIVATE_CHANNEL, w, 1, "NEXT_ACTIVATE_CHANNEL");
	}
	for (i = 0; i < n; i++) {
		u16 sd = 0xc80 | ((off0 + 8 * i) & 0x7f);	/* interval 128, offset in data slots 4..7 */

		w[0] = chans[i];
		w[1] = sd & 0xff;
		w[2] = (sd >> 8) & 0xf;		/* protocol 0 = isochronous */
		w[3] = 4;			/* segment length in slots */
		bcast(SLIM_MSG_MC_NEXT_DEFINE_CHANNEL, w, 4, "NEXT_DEFINE_CHANNEL");
	}
	bcast(SLIM_MSG_MC_RECONFIGURE_NOW, NULL, 0, "RECONFIGURE_NOW");
	return 0;
}

static void __exit slimchan_exit(void)
{
}

module_init(slimchan_init);
module_exit(slimchan_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: define/activate SLIMbus channels from the manager");
