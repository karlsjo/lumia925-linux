// SPDX-License-Identifier: GPL-2.0
/*
 * lumia-audio: Nokia Lumia 925 (MSM8960 + WCD9310 "Tabla" 2.0) speaker + headphone playback.
 *
 * v6 (2026-12-02): STEREO: right channel via MSM port 18 / BAM pipe 25 -> channel 139 -> Tabla RX port 11 ->
 * RX2 -> HPHR; ALSA buffer is interleaved, each period is split into per-pipe staging slots QUEUE_AHEAD
 * periods ahead; speaker gets L+R (RX3 MIX1 INP1 + INP2).
 * v5 (2026-12-02): headphones: RX1/RX2 interpolators (same mono signal) -> charge pump -> HPHL/HPHR.
 * ALSA enum "Output" (Speaker/Headphones) selects the analog path, switched live while playing; set by
 * /usr/local/bin/lumia-jackd from the jack switch (PM8921 GPIO 38, 0 = plugged).
 *
 * Data path (no LPASS Q6 DSP involved):
 *   ALSA buffer --BAM system-mode pipe (apps EE1)--> MSM SLIMbus PGD port 17 --SLIMbus channel 138-->
 *   Tabla RX port 10 (SLIM RX1) -> RX3 interpolator -> LINEOUT1 (+), RX4 DSM_INV -> LINEOUT3 (-)
 *   -> external speaker amplifier (enable = PM8921 GPIO 19) -> bottom loudspeaker.
 *
 * Assumes the platform side is already up (done by /usr/local/bin/lumia-audio-up for now): Tabla reset
 * pulsed before the SLIMbus controller started, LPASS clocks (SLIMbus, BAM, 12.288 MHz codec MCLK), the
 * revived qcom-ctrl SLIMbus manager and the SLIMbus BAM global/trust init.
 *
 * Out-of-tree bring-up module: binds to the Tabla SLIMbus devices (217:60:1:0 codec/PGD, 217:60:0:0
 * interface), finds the MSM PGD (217:1:5:0), and registers a platform device + ASoC card "Lumia925".
 * Playback: 48 kHz, S16_LE, stereo since v6 (use plughw/default for mono or other rates).
 * DMA progress is polled with an hrtimer (no BAM IRQ wired up yet).
 *
 * Codec sequences follow the downstream Code Aurora wcd9310.c / wcd9xxx-core.c (TABLA 2.0 branches) and
 * the SLIMbus message sequence follows downstream slimbus-core slim_reconfigure_now().
 */
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/seq_file.h>
#include <linux/dma-mapping.h>
#include <linux/hrtimer.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/slimbus.h>
#include <linux/uaccess.h>
#include <sound/pcm.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/tlv.h>
#include "slimbus.h"

#define DRV_NAME		"lumia-audio"

/* SLIMbus manager + PGD (v1 register layout) and SLIMbus BAM (v1.3 layout) */
#define SLIM_BASE		0x28080000
#define SLIM_SIZE		0x2000
#define BAM_BASE		0x28084000
#define BAM_SIZE		0x2000
#define PGD_PORT_CFG(n)		(0x1080 + 32 * (n))
#define PGD_PORT_STAT(n)	(0x1084 + 32 * (n))
#define PGD_PORT_CFG_EN		BIT(0)
#define PGD_PORT_CFG_WM(x)	((x) << 1)
#define PGD_PORT_CFG_PACK	BIT(6)
#define BAM_P_CTRL(p)		(128 * (p))
#define BAM_P_RST(p)		(128 * (p) + 0x04)
#define BAM_P_IRQ_EN(p)		(128 * (p) + 0x18)
#define BAM_P_SW_OFSTS(p)	(0x1000 + 64 * (p))
#define BAM_P_EVNT_REG(p)	(0x1018 + 64 * (p))
#define BAM_P_DESC_ADDR(p)	(0x101c + 64 * (p))
#define BAM_P_FIFO_SIZES(p)	(0x1020 + 64 * (p))
#define BAM_P_EVNT_TRSHLD(p)	(0x1028 + 64 * (p))
#define BAM_P_EN		BIT(1)
#define BAM_P_SYS_MODE		BIT(5)

#define APPS_PORT		17	/* MSM PGD port owned by the apps EE (PGD_OWN_EE1 = ports 17..22) */
#define SLIM_CH			138	/* data channel (downstream: Tabla RX port + 128) */
#define TABLA_RX_PORT		10	/* Tabla slave RX port 10 = "SLIM RX1" */
/* v6 stereo: right channel on a second path: MSM port 18 -> channel 139 -> Tabla RX port 11 ("SLIM RX2") */
#define APPS_PORT_R		18
#define SLIM_CH_R		139
#define TABLA_RX_PORT_R		11
#define DESC_FIFO_SZ		0x200	/* 64 BAM descriptors */
#define MAX_PERIODS		32
/* Each BAM pipe reads one contiguous mono buffer, ALSA/dmix want interleaved stereo: a period is split into
 * per-channel staging slots just before it is queued, QUEUE_AHEAD periods ahead of the hardware. */
#define QUEUE_AHEAD		3
#define STG_SLOTS		4
#define STG_SLOT_SZ		0x4000	/* max mono bytes per period (period_bytes_max / 2) */

#define TABLA_REG(r)		(0x800 + (r))

/* ------------------------------------------------------------------------------------------------ */
/* Tabla register sequences                                                                          */

enum { W, U, D };	/* write, update bits, delay (usec) */
struct tseq { u8 op; u16 reg; u8 mask; u8 val; u32 us; };
#define SW(r, v)	{ W, r, 0xff, v, 0 }
#define SU(r, m, v)	{ U, r, m, v, 0 }
#define SD(us)		{ D, 0, 0, 0, us }

/* core bring-up + probe-time defaults (wcd9xxx_bring_up, tabla_update_reg_defaults, tabla_codec_init_reg) */
static const struct tseq tabla_init[] = {
	SW(0x088, 0x04), SW(0x080, 0x00), SD(5000), SW(0x080, 0x03), SW(0x088, 0x03),
	SW(0x12c, 0x24), SW(0x132, 0x24), SW(0x138, 0x24), SW(0x1a6, 0x57), SW(0x1a7, 0x56),
	SW(0x1ba, 0xa6), SW(0x1bd, 0x02), SW(0x1c1, 0x03), SW(0x1dd, 0x10),
	SW(0x2b4, 0x78), SW(0x2bc, 0x78), SW(0x2c4, 0x78), SW(0x2cc, 0x78), SW(0x2d4, 0x78),
	SW(0x2dc, 0x78), SW(0x2e4, 0x78),
	SW(0x2b5, 0xa0), SW(0x2bd, 0xa0), SW(0x2c5, 0x80), SW(0x2cd, 0x80), SW(0x2d5, 0x80),
	SW(0x2dd, 0x80), SW(0x2e5, 0x80),
	SW(0x322, 0x1b), SW(0x133, 0x02), SW(0x13e, 0x24),
	SU(0x1aa, 0xe0, 0x60), SW(0x1a0, 0xff), SW(0x048, 0x03),
	SU(0x1ae, 0x10, 0x10), SU(0x1b4, 0x10, 0x10), SU(0x1cd, 0x10, 0x10), SU(0x1d1, 0x10, 0x10),
	SU(0x1d5, 0x10, 0x10), SU(0x1d9, 0x10, 0x10),
	SU(0x3b0, 0x3c, 0x14), SW(0x3ae, 0xaa), SW(0x3af, 0xaa), SW(0x100, 0x1c),
	/* speaker routing (mixer state, harmless while powered down):
	 * RX3 MIX1 INP1 = RX1, RX4 DSM MUX = DSM_INV (inverted RX3 -> LINEOUT3), RX3/RX4 at 48 kHz */
	SU(0x386, 0xff, 0x65), SU(0x2cd, 0x10, 0x10), SU(0x2c4, 0xe0, 0x60), SU(0x2cc, 0xe0, 0x60),
	/* headphone routing: RX1 MIX1 INP1 = SLIM RX1 (left), RX2 MIX1 INP1 = SLIM RX2 (right) (v6 stereo; v5 fed
	 * RX1 to both), RX1/RX2 at 48 kHz. Speaker (above, v6): RX3 MIX1 INP1 = RX1 + INP2 = RX2 = L+R mono. */
	SU(0x380, 0x0f, 0x05), SU(0x383, 0x0f, 0x06), SU(0x2b4, 0xe0, 0x60), SU(0x2bc, 0xe0, 0x60),
};

/* The codec power-up is split in two (2026-11-30): the Tabla SLIMbus RX port only stays alive (interface
 * status 0x80+port = 0x21) while the codec clocks AND the RX3/RX4 interpolator clocks run; switching them off
 * moves it to 0x41 (overflow, silent) and only a disconnect + reconnect, which is unreliable, recovers it.
 * So the digital part is powered once together with the SLIMbus channel and stays on; only the analog
 * part (RX_BIAS, LINEOUT DACs + PAs) and the speaker amp are switched per stream. */

/* digital: MCLK + bandgap + clock block (tabla_mclk_enable), RX4 (DSM inverter) and RX3 interpolators */
static const struct tseq tabla_dig_on[] = {
	/* clock block off, bandgap audio mode, clock block on with external MCLK */
	SU(0x109, 0x04, 0x00), SD(50), SU(0x109, 0x02, 0x02), SU(0x108, 0x05, 0x00), SD(50),
	SU(0x101, 0x80, 0x80), SU(0x101, 0x04, 0x04), SU(0x101, 0x01, 0x01), SD(1000),
	SU(0x101, 0x80, 0x00),
	SU(0x108, 0x08, 0x00), SU(0x108, 0x01, 0x01), SU(0x109, 0x02, 0x00), SU(0x109, 0x04, 0x04),
	SU(0x30f, 0x01, 0x01), SD(50),
	/* RX4 (DSM inverter) + RX3 interpolator reset + clock */
	SU(0x301, 0x08, 0x08), SU(0x301, 0x08, 0x00), SU(0x30d, 0x08, 0x08),
	SU(0x301, 0x04, 0x04), SU(0x301, 0x04, 0x00), SU(0x30d, 0x04, 0x04),
	/* RX1/RX2 interpolators for the headphones (kept running like RX3/RX4) */
	SU(0x301, 0x01, 0x01), SU(0x301, 0x01, 0x00), SU(0x30d, 0x01, 0x01),
	SU(0x301, 0x02, 0x02), SU(0x301, 0x02, 0x00), SU(0x30d, 0x02, 0x02),
};

static const struct tseq tabla_dig_off[] = {
	SU(0x30d, 0x0f, 0x00),
	/* MCLK off, clock block off, bandgap off */
	SU(0x30f, 0x01, 0x00), SU(0x109, 0x04, 0x00), SD(50), SU(0x109, 0x02, 0x02),
	SU(0x108, 0x05, 0x00), SD(50), SW(0x101, 0x50),
};

/* analog: RX_BIAS, LINEOUT1/3 DACs and PAs (DAPM events) */
static const struct tseq tabla_ana_on[] = {
	SU(0x1a2, 0x80, 0x80),
	SU(0x1cf, 0x40, 0x40), SU(0x1d7, 0x40, 0x40), SU(0x1cf, 0x80, 0x80), SU(0x1d7, 0x80, 0x80),
	SU(0x1cd, 0x40, 0x40), SU(0x1d5, 0x40, 0x40), SU(0x1ca, 0x05, 0x05), SD(16000),
};

static const struct tseq tabla_ana_off[] = {
	SU(0x1ca, 0x05, 0x00), SU(0x1cd, 0x40, 0x00), SU(0x1d5, 0x40, 0x00),
	SU(0x1cf, 0xc0, 0x00), SU(0x1d7, 0xc0, 0x00),
	SU(0x1a2, 0x80, 0x00),
};

/* headphones (v5): RX_BIAS -> charge pump (CP_EN + downstream POST_PMU) -> HPHL/HPHR DACs (enable + RX1/RX2
 * switch) -> HPH PAs (CNP_EN, ramped by the CNP wave generator). Off in reverse, CP per downstream PRE_PMD. */
static const struct tseq tabla_hph_on[] = {
	SU(0x1a2, 0x80, 0x80),
	SU(0x307, 0x10, 0x00), SU(0x192, 0x01, 0x01),
	SU(0x30a, 0x01, 0x01), SU(0x327, 0x08, 0x08), SD(200), SU(0x194, 0x10, 0x00),
	SU(0x1b1, 0xc0, 0xc0), SU(0x1b7, 0x40, 0x40), SU(0x1b7, 0x80, 0x80),
	SU(0x1ab, 0x30, 0x30), SD(20000),
};

static const struct tseq tabla_hph_off[] = {
	SU(0x1ab, 0x30, 0x00), SD(10000),
	SU(0x1b1, 0xc0, 0x00), SU(0x1b7, 0xc0, 0x00),
	SU(0x307, 0x10, 0x10), SD(20), SU(0x194, 0x08, 0x08), SU(0x194, 0x10, 0x10),
	SU(0x327, 0x08, 0x00), SU(0x30a, 0x01, 0x00), SU(0x194, 0x08, 0x00), SU(0x192, 0x01, 0x00),
	SU(0x1a2, 0x80, 0x00),
};

enum { OUT_SPEAKER, OUT_HEADPHONES };

/* ------------------------------------------------------------------------------------------------ */

struct lumia_audio {
	struct platform_device *pdev;
	struct slim_device *tabla;		/* 217:60:1:0, codec registers + RX ports */
	struct slim_device *tabla_intf;		/* 217:60:0:0, slave interface registers */
	struct slim_device *msm_pgd;		/* 217:1:5:0, MSM ported generic device */
	struct slim_controller *ctrl;
	struct regmap *pmic;
	void __iomem *slim;
	void __iomem *bam;
	int pipe, pipe_r;
	struct mutex io_lock;

	/* stream state */
	struct snd_pcm_substream *substream;
	void *desc_virt, *desc_virt_r;
	dma_addr_t desc_phys, desc_phys_r;
	void *stg_virt;			/* STG_SLOTS left slots, then STG_SLOTS right slots */
	dma_addr_t stg_phys;
	u32 wofs_r;
	unsigned int queued;		/* periods queued since start (staging slot = queued % STG_SLOTS) */
	struct hrtimer timer;
	ktime_t poll;
	spinlock_t lock;
	bool running;
	bool chan_active;
	bool path_on;
	bool dig_on;		/* codec clocks + RX interpolators running (stay on with the channel) */
	int output;		/* OUT_SPEAKER / OUT_HEADPHONES ("Output" control, set by lumia-jackd) */
	int path_output;	/* output whose analog path is on while path_on */
	u32 wofs, rofs;
	unsigned int periods, period_bytes, next_queue, done;
};

static struct lumia_audio *la_priv;

static int tabla_rd(struct lumia_audio *la, u16 reg)
{
	return slim_readb(la->tabla, TABLA_REG(reg));
}

static int tabla_wr(struct lumia_audio *la, u16 reg, u8 val)
{
	return slim_writeb(la->tabla, TABLA_REG(reg), val);
}

static int tabla_run(struct lumia_audio *la, const struct tseq *s, int n)
{
	int i, v, ret = 0;

	mutex_lock(&la->io_lock);
	for (i = 0; i < n && !ret; i++) {
		switch (s[i].op) {
		case W:
			ret = tabla_wr(la, s[i].reg, s[i].val);
			break;
		case U:
			v = tabla_rd(la, s[i].reg);
			if (v < 0) {
				ret = v;
				break;
			}
			ret = tabla_wr(la, s[i].reg, (v & ~s[i].mask) | (s[i].val & s[i].mask));
			break;
		case D:
			fsleep(s[i].us);
			break;
		}
		if (ret)
			dev_err(&la->pdev->dev, "tabla step %d reg 0x%03x failed: %d\n", i, s[i].reg, ret);
	}
	mutex_unlock(&la->io_lock);
	return ret;
}

/* speaker amp enable: PM8921 GPIO 19 config banks at 0x162 (pinctrl-ssbi leaves the pin disabled when
 * driven through gpiolib, so program the banks directly: power S4, normal function, out high, enable) */
static void spk_amp(struct lumia_audio *la, bool on)
{
	static const u8 on_seq[] = { 0x85, 0xc0, 0x99, 0xb4 };
	int i;

	if (!la->pmic)
		return;
	if (on)
		for (i = 0; i < ARRAY_SIZE(on_seq); i++)
			regmap_write(la->pmic, 0x162, on_seq[i]);
	else
		regmap_write(la->pmic, 0x162, 0x98);
}

/* ------------------------------------------------------------------------------------------------ */
/* SLIMbus channel                                                                                   */

static int slim_msg(struct lumia_audio *la, u8 mc, bool bcast, u8 laddr, u8 *data, u8 len)
{
	struct slim_val_inf msg = { .wbuf = data, .num_bytes = len };
	struct slim_msg_txn txn = {
		.mt = SLIM_MSG_MT_CORE, .mc = mc, .msg = len ? &msg : NULL,
		.dt = bcast ? SLIM_MSG_DEST_BROADCAST : SLIM_MSG_DEST_LOGICALADDR,
		.la = bcast ? 0 : laddr, .rl = len + (bcast ? 3 : 4),
	};
	int ret = slim_do_transfer(la->ctrl, &txn);

	if (ret)
		dev_err(&la->pdev->dev, "SLIMbus mc 0x%02x la 0x%x failed: %d\n", mc, laddr, ret);
	return ret;
}

/* connect MSM PGD port 17 (source) and Tabla RX port 10 (sink) to channel 138 and define/activate it:
 * 48 kHz (presence rate 0x83 = frequency locked), 16-bit (segment length 4 slots), hard isochronous,
 * subframe mode 0x11 (8-slot subframes, 4 control slots), segment distribution interval 128 slots
 * (12 segments per 1536-slot superframe) at offset 20 */
/* Acknowledge the Tabla slave port interrupts like downstream tabla_slimbus_irq(): for every bit set in
 * PORT_INT_STATUS (0x34..0x36, bit n = port n) read its PORT_INT_SOURCE (0x60 + n: bit0 overflow, bit1
 * underflow, bit2 port closed), then write 0xff to PORT_INT_CLR (0x38..0x3a). Writing CLR alone does not
 * clear a pending status. Returns the source bits seen for our RX port. */
static int tabla_port_irq_ack(struct lumia_audio *la)
{
	int i, j, st, src, rx = 0;

	for (i = 0; i < 3; i++) {
		st = slim_readb(la->tabla_intf, TABLA_REG(0x34 + i));
		if (st <= 0)
			continue;
		for (j = 0; j < 8; j++) {
			if (!(st & BIT(j)))
				continue;
			src = slim_readb(la->tabla_intf, TABLA_REG(0x60 + i * 8 + j));
			if ((i * 8 + j == TABLA_RX_PORT || i * 8 + j == TABLA_RX_PORT_R) && src > 0)
				rx |= src;
		}
		slim_writeb(la->tabla_intf, TABLA_REG(0x38 + i), 0xff);
	}
	return rx;
}

static int slim_chan_try(struct lumia_audio *la)
{
	u8 w[4];
	int i, ret;

	/* Tabla interface: enable + clear the slave port interrupts (a pending DISCONNECT from the previous
	 * stream leaves the port in state 0x32 instead of 0x21 and it never plays), then RX port 10
	 * multichannel group + watermark 12 bytes + enable */
	for (i = 0; i < 3; i++)
		slim_writeb(la->tabla_intf, TABLA_REG(0x30 + i), 0xff);	/* PORT_INT_EN */
	tabla_port_irq_ack(la);
	/* RX ports 10 + 11 as one multichannel group (downstream wcd9xxx_cfg_slim_sch_rx: cumulative mask) */
	ret = slim_writeb(la->tabla_intf, TABLA_REG(0x180 + 4 * TABLA_RX_PORT), 0x01);
	ret = ret ?: slim_writeb(la->tabla_intf, TABLA_REG(0x040 + TABLA_RX_PORT), (2 << 1) | 1);
	ret = ret ?: slim_writeb(la->tabla_intf, TABLA_REG(0x180 + 4 * TABLA_RX_PORT_R), 0x03);
	ret = ret ?: slim_writeb(la->tabla_intf, TABLA_REG(0x040 + TABLA_RX_PORT_R), (2 << 1) | 1);
	if (ret)
		return ret;

	w[0] = APPS_PORT; w[1] = SLIM_CH;
	ret = slim_msg(la, SLIM_MSG_MC_CONNECT_SOURCE, false, la->msm_pgd->laddr, w, 2);
	w[0] = APPS_PORT_R; w[1] = SLIM_CH_R;
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_CONNECT_SOURCE, false, la->msm_pgd->laddr, w, 2);
	w[0] = TABLA_RX_PORT; w[1] = SLIM_CH;
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_CONNECT_SINK, false, la->tabla->laddr, w, 2);
	w[0] = TABLA_RX_PORT_R; w[1] = SLIM_CH_R;
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_CONNECT_SINK, false, la->tabla->laddr, w, 2);
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_BEGIN_RECONFIGURATION, true, 0, NULL, 0);
	w[0] = 0x11;
	ret = ret ?: slim_msg(la, 0x45 /* NEXT_SUBFRAME_MODE */, true, 0, w, 1);
	w[0] = SLIM_CH; w[1] = 0x83; w[2] = 0; w[3] = 4;
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_NEXT_DEFINE_CONTENT, true, 0, w, 4);
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_NEXT_ACTIVATE_CHANNEL, true, 0, w, 1);
	w[0] = SLIM_CH_R; w[1] = 0x83; w[2] = 0; w[3] = 4;
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_NEXT_DEFINE_CONTENT, true, 0, w, 4);
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_NEXT_ACTIVATE_CHANNEL, true, 0, w, 1);
	/* segment distribution: interval 128 slots, offsets 20 (left) and 28 (right) - the pair the Q6 test
	 * used for two channels on 2026-11-30 */
	w[0] = SLIM_CH; w[1] = 0x94; w[2] = 0x0c; w[3] = 4;
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_NEXT_DEFINE_CHANNEL, true, 0, w, 4);
	w[0] = SLIM_CH_R; w[1] = 0x9c; w[2] = 0x0c; w[3] = 4;
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_NEXT_DEFINE_CHANNEL, true, 0, w, 4);
	ret = ret ?: slim_msg(la, SLIM_MSG_MC_RECONFIGURE_NOW, true, 0, NULL, 0);
	if (!ret)
		la->chan_active = true;
	return ret;
}

static void slim_chan_down(struct lumia_audio *la)
{
	u8 w[1];
	int i;

	if (!la->chan_active)
		return;
	slim_msg(la, SLIM_MSG_MC_BEGIN_RECONFIGURATION, true, 0, NULL, 0);
	w[0] = SLIM_CH;
	slim_msg(la, SLIM_MSG_MC_NEXT_REMOVE_CHANNEL, true, 0, w, 1);
	w[0] = SLIM_CH_R;
	slim_msg(la, SLIM_MSG_MC_NEXT_REMOVE_CHANNEL, true, 0, w, 1);
	slim_msg(la, SLIM_MSG_MC_RECONFIGURE_NOW, true, 0, NULL, 0);
	w[0] = APPS_PORT;
	slim_msg(la, SLIM_MSG_MC_DISCONNECT_PORT, false, la->msm_pgd->laddr, w, 1);
	w[0] = APPS_PORT_R;
	slim_msg(la, SLIM_MSG_MC_DISCONNECT_PORT, false, la->msm_pgd->laddr, w, 1);
	w[0] = TABLA_RX_PORT;
	slim_msg(la, SLIM_MSG_MC_DISCONNECT_PORT, false, la->tabla->laddr, w, 1);
	w[0] = TABLA_RX_PORT_R;
	slim_msg(la, SLIM_MSG_MC_DISCONNECT_PORT, false, la->tabla->laddr, w, 1);
	slim_writeb(la->tabla_intf, TABLA_REG(0x040 + TABLA_RX_PORT), 0);
	slim_writeb(la->tabla_intf, TABLA_REG(0x040 + TABLA_RX_PORT_R), 0);
	la->chan_active = false;
	/* the Tabla closes the port asynchronously: wait for PORT_CLOSED (downstream waits on dai_wait) */
	for (i = 0; i < 50; i++) {
		if (tabla_port_irq_ack(la) & 0x4)
			return;
		usleep_range(2000, 3000);
	}
	dev_warn(&la->pdev->dev, "Tabla RX port: no PORT_CLOSED after disconnect\n");
}

/* The Tabla RX port does not always take the connection: after RECONFIGURE_NOW its interface status
 * (0x80 + port) should read 0x21 (active), but sporadically it stays 0x42 (idle) or 0x00 and the stream
 * is silent although everything else runs (seen when streams start/stop every few seconds). Verify and
 * redo the whole connect/define/activate sequence until the port is active. */
static unsigned int chan_retries, chan_failures;
static int chan_last_state = -1, chan_last_state_r = -1;

static int slim_chan_up(struct lumia_audio *la)
{
	int attempt, t, st = -1, st_r = -1, ret = 0;

	for (attempt = 0; attempt < 4; attempt++) {
		if (attempt) {
			slim_chan_down(la);
			/* the Tabla needs a few hundred ms after a disconnect before a new connect sticks */
			msleep(150 * attempt);
			chan_retries++;
		}
		ret = slim_chan_try(la);
		if (ret)
			continue;
		for (t = 0; t < 20; t++) {
			usleep_range(1000, 1500);
			st = slim_readb(la->tabla_intf, TABLA_REG(0x80 + TABLA_RX_PORT));
			st_r = slim_readb(la->tabla_intf, TABLA_REG(0x80 + TABLA_RX_PORT_R));
			/* active; 0x00/0x20/0x42 = not connected, 0x41 = overflowed */
			if (st == 0x21 && st_r == 0x21)
				break;
		}
		chan_last_state = st;
		chan_last_state_r = st_r;
		if (st == 0x21 && st_r == 0x21) {
			if (attempt)
				dev_info(&la->pdev->dev, "Tabla RX port active after %d retries\n", attempt);
			return 0;
		}
		dev_warn(&la->pdev->dev, "Tabla RX ports state 0x%02x/0x%02x (src 0x%02x/0x%02x), not active: retry\n",
			 st, st_r, slim_readb(la->tabla_intf, TABLA_REG(0x60 + TABLA_RX_PORT)),
			 slim_readb(la->tabla_intf, TABLA_REG(0x60 + TABLA_RX_PORT_R)));
	}
	chan_failures++;
	dev_err(&la->pdev->dev, "Tabla RX ports not active after %d attempts (state 0x%02x/0x%02x)\n", attempt,
		st, st_r);
	/* keep the stream running (it may still be silent) rather than failing the PCM prepare */
	return ret;
}

/* ------------------------------------------------------------------------------------------------ */
/* BAM pipe (system mode consumer: memory -> SLIMbus port)                                          */

/* Split ALSA period `period` (interleaved S16 stereo) into the next pair of staging slots and queue one
 * descriptor per pipe: left -> la->pipe, right -> la->pipe_r. */
static void period_queue(struct lumia_audio *la, unsigned int period)
{
	struct snd_pcm_runtime *rt = la->substream->runtime;
	unsigned int slot = la->queued % STG_SLOTS, n = la->period_bytes / 4, i;
	const s16 *src = (const s16 *)(rt->dma_area + period * la->period_bytes);
	s16 *l = la->stg_virt + slot * STG_SLOT_SZ;
	s16 *r = la->stg_virt + (STG_SLOTS + slot) * STG_SLOT_SZ;
	u32 *d;

	for (i = 0; i < n; i++) {
		l[i] = src[2 * i];
		r[i] = src[2 * i + 1];
	}
	d = la->desc_virt + la->wofs;
	d[0] = la->stg_phys + slot * STG_SLOT_SZ;
	d[1] = (n * 2) & 0xffff;		/* size [15:0], flags [31:16] = 0 */
	la->wofs = (la->wofs + 8) % DESC_FIFO_SZ;
	d = la->desc_virt_r + la->wofs_r;
	d[0] = la->stg_phys + (STG_SLOTS + slot) * STG_SLOT_SZ;
	d[1] = (n * 2) & 0xffff;
	la->wofs_r = (la->wofs_r + 8) % DESC_FIFO_SZ;
	la->queued++;
}

static void bam_pipe_setup(struct lumia_audio *la, int p, dma_addr_t desc_phys, void *desc_virt)
{
	writel(1, la->bam + BAM_P_RST(p));
	writel(0, la->bam + BAM_P_RST(p));
	writel(0, la->bam + BAM_P_IRQ_EN(p));
	writel(BAM_P_SYS_MODE, la->bam + BAM_P_CTRL(p));
	writel(0x200, la->bam + BAM_P_EVNT_TRSHLD(p));
	writel(desc_phys, la->bam + BAM_P_DESC_ADDR(p));
	writel(DESC_FIFO_SZ, la->bam + BAM_P_FIFO_SIZES(p));
	memset(desc_virt, 0, DESC_FIFO_SZ);
}

static void bam_start(struct lumia_audio *la)
{
	unsigned int i, ahead = min_t(unsigned int, QUEUE_AHEAD, la->periods - 1);

	bam_pipe_setup(la, la->pipe, la->desc_phys, la->desc_virt);
	bam_pipe_setup(la, la->pipe_r, la->desc_phys_r, la->desc_virt_r);
	la->wofs = la->rofs = la->wofs_r = 0;
	la->done = 0;
	la->queued = 0;
	for (i = 0; i < ahead; i++)
		period_queue(la, i);
	la->next_queue = ahead % la->periods;
	wmb();
	/* both pipes enabled back to back so left and right start on the same SLIMbus frame (or close) */
	writel(BAM_P_SYS_MODE | BAM_P_EN, la->bam + BAM_P_CTRL(la->pipe));
	writel(BAM_P_SYS_MODE | BAM_P_EN, la->bam + BAM_P_CTRL(la->pipe_r));
	writel(la->wofs, la->bam + BAM_P_EVNT_REG(la->pipe));
	writel(la->wofs_r, la->bam + BAM_P_EVNT_REG(la->pipe_r));
}

static void bam_stop(struct lumia_audio *la)
{
	writel(BAM_P_SYS_MODE, la->bam + BAM_P_CTRL(la->pipe));
	writel(BAM_P_SYS_MODE, la->bam + BAM_P_CTRL(la->pipe_r));
}

/* The MSM PGD port must be enabled while the channel is defined/activated, otherwise it does not latch
 * the channel parameters (PGD_PORT_PARAM stays 0) and never requests data. */
static void pgd_port_enable(struct lumia_audio *la, bool on)
{
	u32 v = on ? PGD_PORT_CFG_WM(8) | PGD_PORT_CFG_PACK | PGD_PORT_CFG_EN : 0;

	writel(v, la->slim + PGD_PORT_CFG(APPS_PORT));
	writel(v, la->slim + PGD_PORT_CFG(APPS_PORT_R));
}

static enum hrtimer_restart lumia_timer(struct hrtimer *t)
{
	struct lumia_audio *la = container_of(t, struct lumia_audio, timer);
	unsigned int n = 0;
	unsigned long flags;
	u32 r;

	spin_lock_irqsave(&la->lock, flags);
	if (!la->running) {
		spin_unlock_irqrestore(&la->lock, flags);
		return HRTIMER_NORESTART;
	}
	/* progress is taken from the left pipe; the right one runs on the same SLIMbus frame clock */
	r = readl(la->bam + BAM_P_SW_OFSTS(la->pipe)) & 0xffff;
	while (la->rofs != r && n < MAX_PERIODS) {
		/* one period played: split + queue the period QUEUE_AHEAD periods further on */
		la->rofs = (la->rofs + 8) % DESC_FIFO_SZ;
		period_queue(la, la->next_queue);
		la->next_queue = (la->next_queue + 1) % la->periods;
		la->done++;
		n++;
	}
	if (n) {
		wmb();
		writel(la->wofs, la->bam + BAM_P_EVNT_REG(la->pipe));
		writel(la->wofs_r, la->bam + BAM_P_EVNT_REG(la->pipe_r));
	}
	spin_unlock_irqrestore(&la->lock, flags);
	if (n)
		snd_pcm_period_elapsed(la->substream);
	hrtimer_forward_now(t, la->poll);
	return HRTIMER_RESTART;
}

/* ------------------------------------------------------------------------------------------------ */
/* PCM component (CPU side)                                                                          */

static const struct snd_pcm_hardware lumia_pcm_hw = {
	.info = SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_MMAP_VALID | SNDRV_PCM_INFO_INTERLEAVED |
		SNDRV_PCM_INFO_BLOCK_TRANSFER,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = 48000, .rate_max = 48000,
	.channels_min = 2, .channels_max = 2,	/* v6: stereo (plug/dmix upmix mono sources) */
	.buffer_bytes_max = MAX_PERIODS * 0x8000,
	.period_bytes_min = 1920,		/* 10 ms */
	.period_bytes_max = 2 * STG_SLOT_SZ,
	.periods_min = QUEUE_AHEAD + 1, .periods_max = MAX_PERIODS,
};

static int lumia_pcm_open(struct snd_soc_component *c, struct snd_pcm_substream *ss)
{
	struct lumia_audio *la = la_priv;
	int ret;

	snd_soc_set_runtime_hwparams(ss, &lumia_pcm_hw);
	ret = snd_pcm_hw_constraint_step(ss->runtime, 0, SNDRV_PCM_HW_PARAM_PERIOD_BYTES, 8);
	if (ret < 0)
		return ret;
	ret = snd_pcm_hw_constraint_integer(ss->runtime, SNDRV_PCM_HW_PARAM_PERIODS);
	if (ret < 0)
		return ret;
	la->substream = ss;
	return 0;
}

static int lumia_pcm_close(struct snd_soc_component *c, struct snd_pcm_substream *ss)
{
	la_priv->substream = NULL;
	return 0;
}

static int lumia_pcm_hw_params(struct snd_soc_component *c, struct snd_pcm_substream *ss,
			       struct snd_pcm_hw_params *p)
{
	struct lumia_audio *la = la_priv;

	la->periods = params_periods(p);
	la->period_bytes = params_period_bytes(p);
	/* poll at a quarter period (min 2 ms) */
	la->poll = ns_to_ktime(max_t(u64, 2000000ULL,
			div_u64((u64)params_period_size(p) * NSEC_PER_SEC, 48000 * 4)));
	return 0;
}

static int lumia_pcm_trigger(struct snd_soc_component *c, struct snd_pcm_substream *ss, int cmd)
{
	struct lumia_audio *la = la_priv;
	unsigned long flags;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
	case SNDRV_PCM_TRIGGER_PAUSE_RELEASE:
		spin_lock_irqsave(&la->lock, flags);
		bam_start(la);
		la->running = true;
		spin_unlock_irqrestore(&la->lock, flags);
		hrtimer_start(&la->timer, la->poll, HRTIMER_MODE_REL);
		return 0;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
	case SNDRV_PCM_TRIGGER_PAUSE_PUSH:
		spin_lock_irqsave(&la->lock, flags);
		la->running = false;
		bam_stop(la);
		spin_unlock_irqrestore(&la->lock, flags);
		hrtimer_try_to_cancel(&la->timer);
		return 0;
	}
	return -EINVAL;
}

static int lumia_pcm_sync_stop(struct snd_soc_component *c, struct snd_pcm_substream *ss)
{
	hrtimer_cancel(&la_priv->timer);
	return 0;
}

static snd_pcm_uframes_t lumia_pcm_pointer(struct snd_soc_component *c, struct snd_pcm_substream *ss)
{
	struct lumia_audio *la = la_priv;

	return bytes_to_frames(ss->runtime, (la->done % la->periods) * la->period_bytes);
}

static int lumia_pcm_new(struct snd_soc_component *c, struct snd_soc_pcm_runtime *rtd)
{
	snd_pcm_set_managed_buffer_all(rtd->pcm, SNDRV_DMA_TYPE_DEV, c->dev,
				       MAX_PERIODS * 0x8000, MAX_PERIODS * 0x8000);
	return 0;
}

static const struct snd_soc_component_driver lumia_cpu_component = {
	.name = "lumia-slim-pcm",
	.module_get_upon_open = 1,
	.open = lumia_pcm_open,
	.close = lumia_pcm_close,
	.hw_params = lumia_pcm_hw_params,
	.trigger = lumia_pcm_trigger,
	.sync_stop = lumia_pcm_sync_stop,
	.pointer = lumia_pcm_pointer,
	.pcm_new = lumia_pcm_new,
};

static struct snd_soc_dai_driver lumia_cpu_dai = {
	.name = "lumia-slim-rx",
	.playback = {
		.stream_name = "SLIM Playback",
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
		.rates = SNDRV_PCM_RATE_48000,
		.channels_min = 2, .channels_max = 2,
	},
};

/* ------------------------------------------------------------------------------------------------ */
/* Codec component (Tabla)                                                                           */

static unsigned int tabla_c_read(struct snd_soc_component *c, unsigned int reg)
{
	int v;

	mutex_lock(&la_priv->io_lock);
	v = tabla_rd(la_priv, reg);
	mutex_unlock(&la_priv->io_lock);
	return v < 0 ? 0 : v;
}

static int tabla_c_write(struct snd_soc_component *c, unsigned int reg, unsigned int val)
{
	int ret;

	mutex_lock(&la_priv->io_lock);
	ret = tabla_wr(la_priv, reg, val);
	mutex_unlock(&la_priv->io_lock);
	return ret;
}

static const DECLARE_TLV_DB_SCALE(digital_gain, -8400, 100, 0);
static const DECLARE_TLV_DB_SCALE(line_gain, -1800, 150, 0);	/* 1.5 dB/step is a guess */

static void path_on(struct lumia_audio *la, int out)
{
	if (out == OUT_HEADPHONES) {
		tabla_run(la, tabla_hph_on, ARRAY_SIZE(tabla_hph_on));
	} else {
		tabla_run(la, tabla_ana_on, ARRAY_SIZE(tabla_ana_on));
		spk_amp(la, true);
	}
	la->path_output = out;
}

static void path_off(struct lumia_audio *la)
{
	if (la->path_output == OUT_HEADPHONES) {
		tabla_run(la, tabla_hph_off, ARRAY_SIZE(tabla_hph_off));
	} else {
		spk_amp(la, false);
		tabla_run(la, tabla_ana_off, ARRAY_SIZE(tabla_ana_off));
	}
}

static const char * const output_text[] = { "Speaker", "Headphones" };
static SOC_ENUM_SINGLE_EXT_DECL(output_enum, output_text);

static int output_get(struct snd_kcontrol *kc, struct snd_ctl_elem_value *uc)
{
	uc->value.enumerated.item[0] = la_priv->output;
	return 0;
}

/* switches the analog path at once when a stream is playing (jack plugged/unplugged mid-song) */
static int output_put(struct snd_kcontrol *kc, struct snd_ctl_elem_value *uc)
{
	struct lumia_audio *la = la_priv;
	int out = uc->value.enumerated.item[0];

	if (out > OUT_HEADPHONES)
		return -EINVAL;
	if (out == la->output)
		return 0;
	la->output = out;
	if (la->path_on && la->path_output != out) {
		path_off(la);
		path_on(la, out);
	}
	dev_info(&la->pdev->dev, "output: %s\n", output_text[out]);
	return 1;
}

static const struct snd_kcontrol_new tabla_controls[] = {
	SOC_SINGLE_S8_TLV("Speaker Digital Volume", 0x2c7, -84, 40, digital_gain),
	SOC_DOUBLE_R_TLV("Speaker Volume", 0x1cd, 0x1d5, 0, 12, 1, line_gain),
	SOC_DOUBLE_R_S_TLV("Headphone Digital Volume", 0x2b7, 0x2bf, 0, -84, 40, 7, 0, digital_gain),
	SOC_DOUBLE_R_TLV("Headphone Volume", 0x1ae, 0x1b4, 0, 12, 1, line_gain),
	SOC_ENUM_EXT("Output", output_enum, output_get, output_put),
};

static int tabla_c_probe(struct snd_soc_component *c)
{
	int ret = tabla_run(la_priv, tabla_init, ARRAY_SIZE(tabla_init));

	if (ret)
		return ret;
	/* conservative defaults (user found digital 0 dB + lineout step 4 very loud):
	 * digital -18 dB on RX3/RX4, lineout gain step 10 (0 = loudest .. 12 = quietest) */
	tabla_wr(la_priv, 0x2c7, 0xee);		/* -18 dB */
	tabla_wr(la_priv, 0x2cf, 0xee);
	snd_soc_component_update_bits(c, 0x1cd, 0x0f, 10);
	snd_soc_component_update_bits(c, 0x1d5, 0x0f, 10);
	/* headphones: start VERY quiet (ears!): digital -40 dB, HPH gain step 12 (quietest) */
	tabla_wr(la_priv, 0x2b7, 0xd8);		/* -40 dB */
	tabla_wr(la_priv, 0x2bf, 0xd8);
	snd_soc_component_update_bits(c, 0x1ae, 0x0f, 12);
	snd_soc_component_update_bits(c, 0x1b4, 0x0f, 12);
	return 0;
}

/* (Re)build the always-on part: codec digital (clocks + interpolators) and the SLIMbus channel. The Tabla
 * port only connects reliably while the codec clocks run, so digital first, then the channel. */
static int lumia_dig_chan_up(struct lumia_audio *la)
{
	int vol, hvl, hvr, ret;

	if (la->chan_active && la->dig_on &&
	    slim_readb(la->tabla_intf, TABLA_REG(0x80 + TABLA_RX_PORT)) == 0x21 &&
	    slim_readb(la->tabla_intf, TABLA_REG(0x80 + TABLA_RX_PORT_R)) == 0x21)
		return 0;
	if (la->chan_active) {
		dev_warn(&la->pdev->dev, "Tabla RX ports not active (0x%02x/0x%02x): rebuilding channels\n",
			 slim_readb(la->tabla_intf, TABLA_REG(0x80 + TABLA_RX_PORT)),
			 slim_readb(la->tabla_intf, TABLA_REG(0x80 + TABLA_RX_PORT_R)));
		slim_chan_down(la);
	}
	if (!la->dig_on) {
		/* the interpolator volume must be re-applied once its clock runs (downstream POST_PMU) */
		mutex_lock(&la->io_lock);
		vol = tabla_rd(la, 0x2c7);
		hvl = tabla_rd(la, 0x2b7);
		hvr = tabla_rd(la, 0x2bf);
		mutex_unlock(&la->io_lock);
		ret = tabla_run(la, tabla_dig_on, ARRAY_SIZE(tabla_dig_on));
		if (ret)
			return ret;
		if (vol >= 0)
			tabla_wr(la, 0x2c7, vol);
		if (hvl >= 0)
			tabla_wr(la, 0x2b7, hvl);
		if (hvr >= 0)
			tabla_wr(la, 0x2bf, hvr);
		la->dig_on = true;
	}
	pgd_port_enable(la, true);
	ret = slim_chan_up(la);
	if (ret)
		pgd_port_enable(la, false);
	return ret;
}

static void lumia_dig_chan_down(struct lumia_audio *la)
{
	if (la->chan_active) {
		slim_chan_down(la);
		pgd_port_enable(la, false);
	}
	if (la->dig_on) {
		tabla_run(la, tabla_dig_off, ARRAY_SIZE(tabla_dig_off));
		la->dig_on = false;
	}
}

static int tabla_dai_prepare(struct snd_pcm_substream *ss, struct snd_soc_dai *dai)
{
	struct lumia_audio *la = la_priv;
	int ret;

	if (la->path_on)
		return 0;
	ret = lumia_dig_chan_up(la);
	if (ret)
		return ret;
	path_on(la, la->output);
	la->path_on = true;
	return 0;
}

/* Per stream only the speaker amp and the codec analog path are switched off. The SLIMbus channel (MSM port 17
 * -> channel 138 -> Tabla RX port 10) and the codec digital part stay up: a DISCONNECT makes the Tabla close its
 * port asynchronously and a reconnect soon after often leaves it dead (0x00); stopping the codec or interpolator
 * clocks kills it too (0x41). */
static int tabla_dai_hw_free(struct snd_pcm_substream *ss, struct snd_soc_dai *dai)
{
	struct lumia_audio *la = la_priv;

	if (!la->path_on)
		return 0;
	path_off(la);
	la->path_on = false;
	return 0;
}

static const struct snd_soc_dai_ops tabla_dai_ops = {
	.prepare = tabla_dai_prepare,
	.hw_free = tabla_dai_hw_free,
};

static struct snd_soc_dai_driver tabla_dai = {
	.name = "tabla-rx1",
	.playback = {
		.stream_name = "AIF1 Playback",
		.formats = SNDRV_PCM_FMTBIT_S16_LE,
		.rates = SNDRV_PCM_RATE_48000,
		.channels_min = 2, .channels_max = 2,
	},
	.ops = &tabla_dai_ops,
};

static const struct snd_soc_component_driver tabla_component = {
	.name = "lumia-tabla",
	.module_get_upon_open = 1,
	.probe = tabla_c_probe,
	.read = tabla_c_read,
	.write = tabla_c_write,
	.controls = tabla_controls,
	.num_controls = ARRAY_SIZE(tabla_controls),
};

/* ------------------------------------------------------------------------------------------------ */
/* Card                                                                                              */

SND_SOC_DAILINK_DEFS(spk,
	DAILINK_COMP_ARRAY(COMP_CPU("lumia-slim-rx")),
	DAILINK_COMP_ARRAY(COMP_CODEC(NULL, "tabla-rx1")),
	DAILINK_COMP_ARRAY(COMP_PLATFORM(NULL)));

static struct snd_soc_dai_link lumia_links[] = {
	{
		.name = "Speaker",
		.stream_name = "Speaker Playback",
		.playback_only = 1,
		SND_SOC_DAILINK_REG(spk),
	},
};

static struct snd_soc_card lumia_card = {
	.name = "Lumia925",
	.owner = THIS_MODULE,
	.dai_link = lumia_links,
	.num_links = ARRAY_SIZE(lumia_links),
};

/* ------------------------------------------------------------------------------------------------ */
/* Setup                                                                                             */

static int find_msm_pgd(struct device *dev, void *data)
{
	struct slim_device *sd = to_slim_device(dev);

	if (sd->e_addr.manf_id == 0x217 && sd->e_addr.prod_code == 0x1 && sd->e_addr.dev_index == 5 &&
	    sd->is_laddr_valid)
		la_priv->msm_pgd = sd;
	return 0;
}

/* debugfs: /sys/kernel/debug/lumia-audio = key codec + interface + MSM port state */
static int lumia_dbg_show(struct seq_file *s, void *unused)
{
	static const u16 cregs[] = { 0x080, 0x088, 0x101, 0x108, 0x109, 0x1a2, 0x1ca, 0x1cd, 0x1cf, 0x1d5,
				     0x1d7, 0x2c4, 0x2c5, 0x2c7, 0x2cd, 0x301, 0x30d, 0x30f, 0x386, 0x3ae,
				     0x192, 0x194, 0x1ab, 0x1ae, 0x1b1, 0x1b3, 0x1b4, 0x1b7, 0x1b9, 0x2b7, 0x2bf, 0x380, 0x383 };
	static const u16 iregs[] = { 0x034, 0x035, 0x036, 0x04a, 0x04b, 0x06a, 0x06b, 0x08a, 0x08b, 0x1a8, 0x1ac };
	struct lumia_audio *la = la_priv;
	int i;

	mutex_lock(&la->io_lock);
	seq_puts(s, "codec:");
	for (i = 0; i < ARRAY_SIZE(cregs); i++)
		seq_printf(s, " %03x=%02x", cregs[i], tabla_rd(la, cregs[i]) & 0xff);
	seq_puts(s, "\nintf: ");
	for (i = 0; i < ARRAY_SIZE(iregs); i++)
		seq_printf(s, " %03x=%02x", iregs[i],
			   slim_readb(la->tabla_intf, TABLA_REG(iregs[i])) & 0xff);
	mutex_unlock(&la->io_lock);
	seq_printf(s, "\nmsm port %d: cfg %08x stat %08x param %08x; pipe %d ctrl %08x sw_ofsts %08x evnt %08x\n",
		   APPS_PORT, readl(la->slim + PGD_PORT_CFG(APPS_PORT)), readl(la->slim + PGD_PORT_STAT(APPS_PORT)),
		   readl(la->slim + PGD_PORT_CFG(APPS_PORT) + 8), la->pipe, readl(la->bam + BAM_P_CTRL(la->pipe)),
		   readl(la->bam + BAM_P_SW_OFSTS(la->pipe)), readl(la->bam + BAM_P_EVNT_REG(la->pipe)));
	seq_printf(s, "msm port %d: cfg %08x stat %08x param %08x; pipe %d ctrl %08x sw_ofsts %08x evnt %08x\n",
		   APPS_PORT_R, readl(la->slim + PGD_PORT_CFG(APPS_PORT_R)),
		   readl(la->slim + PGD_PORT_STAT(APPS_PORT_R)), readl(la->slim + PGD_PORT_CFG(APPS_PORT_R) + 8),
		   la->pipe_r, readl(la->bam + BAM_P_CTRL(la->pipe_r)), readl(la->bam + BAM_P_SW_OFSTS(la->pipe_r)),
		   readl(la->bam + BAM_P_EVNT_REG(la->pipe_r)));
	seq_printf(s, "chan_retries %u chan_failures %u last_port_state 0x%02x/0x%02x\n", chan_retries,
		   chan_failures, chan_last_state & 0xff, chan_last_state_r & 0xff);
	seq_printf(s, "path_on %d chan_active %d running %d done %u periods %u period_bytes %u\n",
		   la->path_on, la->chan_active, la->running, la->done, la->periods, la->period_bytes);
	seq_printf(s, "output %s path_output %s\n", output_text[la->output], output_text[la->path_output]);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(lumia_dbg);
static struct dentry *lumia_dbg_dentry, *lumia_ctl_dentry;

/* debug control (/sys/kernel/debug/lumia-audio-ctl), one command per write, results in dmesg:
 *   r REG / w REG VAL   codec (PGD) register        R REG / W REG VAL   interface register
 *   codec_on / codec_off   speaker path sequence    amp_on / amp_off
 *   chan_up / chan_down / chan_try   SLIMbus channel    ack   port irq acknowledge
 *   state   port 10 state + irq regs */
static ssize_t lumia_ctl_write(struct file *f, const char __user *ubuf, size_t len, loff_t *ppos)
{
	struct lumia_audio *la = la_priv;
	struct device *dev = &la->pdev->dev;
	char buf[48], cmd[16];
	unsigned int reg = 0, val = 0;
	int n, ret = 0;

	if (len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	n = sscanf(buf, "%15s %x %x", cmd, &reg, &val);
	if (n < 1)
		return -EINVAL;
	if (!strcmp(cmd, "r") && n >= 2)
		dev_info(dev, "ctl: codec %03x = %02x\n", reg, tabla_rd(la, reg));
	else if (!strcmp(cmd, "R") && n >= 2)
		dev_info(dev, "ctl: intf %03x = %02x\n", reg, slim_readb(la->tabla_intf, TABLA_REG(reg)));
	else if (!strcmp(cmd, "w") && n == 3)
		dev_info(dev, "ctl: codec %03x <- %02x: %d\n", reg, val, tabla_wr(la, reg, val));
	else if (!strcmp(cmd, "W") && n == 3)
		dev_info(dev, "ctl: intf %03x <- %02x: %d\n", reg, val,
			 slim_writeb(la->tabla_intf, TABLA_REG(reg), val));
	else if (!strcmp(cmd, "codec_on"))
		dev_info(dev, "ctl: codec_on %d %d\n", tabla_run(la, tabla_dig_on, ARRAY_SIZE(tabla_dig_on)),
			 tabla_run(la, tabla_ana_on, ARRAY_SIZE(tabla_ana_on)));
	else if (!strcmp(cmd, "codec_off"))
		dev_info(dev, "ctl: codec_off %d %d\n", tabla_run(la, tabla_ana_off, ARRAY_SIZE(tabla_ana_off)),
			 tabla_run(la, tabla_dig_off, ARRAY_SIZE(tabla_dig_off)));
	else if (!strcmp(cmd, "amp_on") || !strcmp(cmd, "amp_off"))
		spk_amp(la, cmd[5] == 'n');
	else if (!strcmp(cmd, "chan_up")) {
		pgd_port_enable(la, true);
		dev_info(dev, "ctl: chan_up %d\n", slim_chan_up(la));
	} else if (!strcmp(cmd, "chan_try")) {
		pgd_port_enable(la, true);
		dev_info(dev, "ctl: chan_try %d\n", slim_chan_try(la));
	} else if (!strcmp(cmd, "chan_down"))
		slim_chan_down(la);
	else if (!strcmp(cmd, "ack"))
		dev_info(dev, "ctl: ack rx src %02x\n", tabla_port_irq_ack(la));
	else if (!strcmp(cmd, "state"))
		dev_info(dev, "ctl: port state %02x src %02x st %02x %02x %02x cfg %02x\n",
			 slim_readb(la->tabla_intf, TABLA_REG(0x80 + TABLA_RX_PORT)),
			 slim_readb(la->tabla_intf, TABLA_REG(0x60 + TABLA_RX_PORT)),
			 slim_readb(la->tabla_intf, TABLA_REG(0x34)), slim_readb(la->tabla_intf, TABLA_REG(0x35)),
			 slim_readb(la->tabla_intf, TABLA_REG(0x36)),
			 slim_readb(la->tabla_intf, TABLA_REG(0x40 + TABLA_RX_PORT)));
	else
		ret = -EINVAL;
	return ret ?: len;
}

static const struct file_operations lumia_ctl_fops = {
	.owner = THIS_MODULE,
	.write = lumia_ctl_write,
};

static void lumia_free_dma(struct lumia_audio *la, struct device *dev)
{
	if (la->desc_virt)
		dma_free_coherent(dev, DESC_FIFO_SZ, la->desc_virt, la->desc_phys);
	if (la->desc_virt_r)
		dma_free_coherent(dev, DESC_FIFO_SZ, la->desc_virt_r, la->desc_phys_r);
	if (la->stg_virt)
		dma_free_coherent(dev, 2 * STG_SLOTS * STG_SLOT_SZ, la->stg_virt, la->stg_phys);
	la->desc_virt = la->desc_virt_r = la->stg_virt = NULL;
}

/* platform driver probe: ASoC needs a bound driver on the component device (fmt_single_name) */
static int lumia_pdev_probe(struct platform_device *pdev)
{
	struct lumia_audio *la = la_priv;
	struct device *pmic;
	struct device *dev = &pdev->dev;
	u32 stat;
	int ret;

	la->pdev = pdev;
	ret = dma_coerce_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	la->slim = ioremap(SLIM_BASE, SLIM_SIZE);
	la->bam = ioremap(BAM_BASE, BAM_SIZE);
	if (!la->slim || !la->bam) {
		ret = -ENOMEM;
		goto err_map;
	}
	stat = readl(la->slim + PGD_PORT_STAT(APPS_PORT));
	la->pipe = (stat >> 4) & 0xff;
	stat = readl(la->slim + PGD_PORT_STAT(APPS_PORT_R));
	la->pipe_r = (stat >> 4) & 0xff;
	if (!la->pipe_r)		/* PGD port n <-> BAM pipe n + 7 on this SoC */
		la->pipe_r = APPS_PORT_R + 7;
	dev_info(dev, "Tabla la %u/%u, MSM PGD la %u, apps ports %d/%d -> BAM pipes %d/%d\n",
		 la->tabla->laddr, la->tabla_intf->laddr, la->msm_pgd->laddr, APPS_PORT, APPS_PORT_R,
		 la->pipe, la->pipe_r);

	la->desc_virt = dma_alloc_coherent(dev, DESC_FIFO_SZ, &la->desc_phys, GFP_KERNEL);
	la->desc_virt_r = dma_alloc_coherent(dev, DESC_FIFO_SZ, &la->desc_phys_r, GFP_KERNEL);
	la->stg_virt = dma_alloc_coherent(dev, 2 * STG_SLOTS * STG_SLOT_SZ, &la->stg_phys, GFP_KERNEL);
	if (!la->desc_virt || !la->desc_virt_r || !la->stg_virt) {
		ret = -ENOMEM;
		goto err_desc;
	}

	pmic = bus_find_device_by_name(&platform_bus_type, NULL, "500000.ssbi:pmic");
	if (pmic) {
		la->pmic = dev_get_regmap(pmic, NULL);
		put_device(pmic);
	}
	if (!la->pmic)
		dev_warn(dev, "PM8921 regmap not found, speaker amp stays off\n");

	ret = devm_snd_soc_register_component(dev, &lumia_cpu_component, &lumia_cpu_dai, 1);
	if (ret)
		goto err_desc;
	ret = devm_snd_soc_register_component(&la->tabla->dev, &tabla_component, &tabla_dai, 1);
	if (ret)
		goto err_desc;

	spk_codecs[0].name = dev_name(&la->tabla->dev);
	spk_platforms[0].name = dev_name(dev);
	lumia_card.dev = dev;
	ret = snd_soc_register_card(&lumia_card);
	if (ret) {
		dev_err(dev, "card registration failed: %d\n", ret);
		goto err_desc;
	}
	return 0;

err_desc:
	lumia_free_dma(la, dev);
err_map:
	if (la->slim)
		iounmap(la->slim);
	if (la->bam)
		iounmap(la->bam);
	la->slim = la->bam = NULL;
	return ret;
}

static void lumia_pdev_remove(struct platform_device *pdev)
{
	struct lumia_audio *la = la_priv;

	snd_soc_unregister_card(&lumia_card);
	hrtimer_cancel(&la->timer);
	if (la->path_on) {
		path_off(la);
		la->path_on = false;
	}
	lumia_dig_chan_down(la);
	lumia_free_dma(la, &pdev->dev);
	iounmap(la->slim);
	iounmap(la->bam);
}

static struct platform_driver lumia_pdrv = {
	.driver.name = DRV_NAME,
	.probe = lumia_pdev_probe,
	.remove = lumia_pdev_remove,
};

static int lumia_slim_probe(struct slim_device *sd)
{
	struct lumia_audio *la = la_priv;
	int ret = slim_get_logical_addr(sd);

	if (ret) {
		dev_err(&sd->dev, "no logical address: %d\n", ret);
		return ret;
	}
	if (sd->e_addr.dev_index == 1)
		la->tabla = sd;
	else
		la->tabla_intf = sd;
	return 0;
}

static void lumia_slim_remove(struct slim_device *sd)
{
}

static const struct slim_device_id lumia_slim_id[] = {
	{ 0x217, 0x60, 0x0, 0x0 },
	{ 0x217, 0x60, 0x1, 0x0 },
	{ }
};
MODULE_DEVICE_TABLE(slim, lumia_slim_id);

static struct slim_driver lumia_slim_driver = {
	.driver.name = DRV_NAME,
	.probe = lumia_slim_probe,
	.remove = lumia_slim_remove,
	.id_table = lumia_slim_id,
};

static struct platform_device *la_pdev;

static int __init lumia_audio_init(void)
{
	struct platform_device *pdev;
	struct lumia_audio *la;
	int ret;

	la = kzalloc(sizeof(*la), GFP_KERNEL);
	if (!la)
		return -ENOMEM;
	la_priv = la;
	mutex_init(&la->io_lock);
	spin_lock_init(&la->lock);
	hrtimer_setup(&la->timer, lumia_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);

	ret = slim_driver_register(&lumia_slim_driver);
	if (ret)
		goto err_free;
	if (!la->tabla || !la->tabla_intf) {
		pr_err(DRV_NAME ": WCD9310 SLIMbus devices not present (pgd %d intf %d)\n",
		       !!la->tabla, !!la->tabla_intf);
		ret = -ENODEV;
		goto err_drv;
	}
	bus_for_each_dev(&slimbus_bus, NULL, NULL, find_msm_pgd);
	if (!la->msm_pgd) {
		pr_err(DRV_NAME ": MSM PGD 217:1:5:0 not found\n");
		ret = -ENODEV;
		goto err_drv;
	}
	la->ctrl = la->tabla->ctrl;

	ret = platform_driver_register(&lumia_pdrv);
	if (ret)
		goto err_drv;
	pdev = platform_device_register_simple(DRV_NAME, -1, NULL, 0);
	if (IS_ERR(pdev)) {
		ret = PTR_ERR(pdev);
		goto err_pdrv;
	}
	if (!la->slim) {	/* probe failed */
		platform_device_unregister(pdev);
		ret = -ENODEV;
		goto err_pdrv;
	}
	la_pdev = pdev;
	lumia_dbg_dentry = debugfs_create_file(DRV_NAME, 0400, NULL, NULL, &lumia_dbg_fops);
	lumia_ctl_dentry = debugfs_create_file(DRV_NAME "-ctl", 0200, NULL, NULL, &lumia_ctl_fops);
	return 0;

err_pdrv:
	platform_driver_unregister(&lumia_pdrv);
err_drv:
	slim_driver_unregister(&lumia_slim_driver);
err_free:
	kfree(la);
	la_priv = NULL;
	return ret;
}

static void __exit lumia_audio_exit(void)
{
	struct lumia_audio *la = la_priv;

	debugfs_remove(lumia_ctl_dentry);
	debugfs_remove(lumia_dbg_dentry);
	platform_device_unregister(la_pdev);
	platform_driver_unregister(&lumia_pdrv);
	slim_driver_unregister(&lumia_slim_driver);
	kfree(la);
}

module_init(lumia_audio_init);
module_exit(lumia_audio_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Nokia Lumia 925 speaker playback over SLIMbus (WCD9310)");
