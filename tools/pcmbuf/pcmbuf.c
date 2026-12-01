// SPDX-License-Identifier: GPL-2.0
/*
 * pcmbuf: Lumia 925 audio bring-up test. Allocates physically contiguous DMA memory for the LPASS Q6
 * (ASM_DATA_CMD_WRITE takes physical addresses) and fills it with a sine tone:
 * 48 kHz, 16-bit, stereo, `freq` Hz (default 1000; a whole number of periods per buffer so the
 * buffers can be replayed in a loop), amplitude `amp` (default 8000 of 32767).
 *   insmod pcmbuf.ko [nbufs=4] [frames=4800] [freq=1000] [amp=8000]
 * The physical address and size are printed and exported as module parameters (phys, bufsize).
 */
#include <linux/dma-mapping.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/platform_device.h>

static int nbufs = 4;
module_param(nbufs, int, 0444);
static int frames = 4800;
module_param(frames, int, 0444);
static int freq = 1000;
module_param(freq, int, 0444);
static int amp = 8000;
module_param(amp, int, 0444);
static ulong phys;
module_param(phys, ulong, 0444);
static int bufsize;
module_param(bufsize, int, 0444);

static struct platform_device *pdev;
static void *virt;
static dma_addr_t dma;
static size_t total;

/* integer sine via a quarter-wave table, 256 steps per period */
static const s16 qsin[65] = {
	0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512, 10278, 11039,
	11793, 12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159,
	20787, 21403, 22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245,
	27683, 28105, 28510, 28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113, 31356, 31580,
	31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757, 32767,
};

static int isin(unsigned int phase)	/* phase 0..255 -> -32767..32767 */
{
	unsigned int q = phase & 63, quad = (phase >> 6) & 3;

	switch (quad) {
	case 0: return qsin[q];
	case 1: return qsin[64 - q];
	case 2: return -qsin[q];
	default: return -qsin[64 - q];
	}
}

static int __init pcmbuf_init(void)
{
	s16 *p;
	int i;

	pdev = platform_device_register_simple("pcmbuf", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));

	bufsize = frames * 2 * 2;
	total = (size_t)bufsize * nbufs;
	virt = dma_alloc_coherent(&pdev->dev, total, &dma, GFP_KERNEL);
	if (!virt) {
		platform_device_unregister(pdev);
		return -ENOMEM;
	}
	phys = dma;

	p = virt;
	for (i = 0; i < frames * nbufs; i++) {
		/* phase in 1/256 periods: i * freq * 256 / 48000 */
		int s = isin((unsigned int)div_u64((u64)i * freq * 256, 48000)) * amp / 32767;

		p[2 * i] = s;
		p[2 * i + 1] = s;
	}
	pr_info("pcmbuf: %d buffers x %d bytes at phys 0x%08lx (%zu bytes), %d Hz sine amp %d\n",
		nbufs, bufsize, phys, total, freq, amp);
	return 0;
}

static void __exit pcmbuf_exit(void)
{
	dma_free_coherent(&pdev->dev, total, virt, dma);
	platform_device_unregister(pdev);
}

module_init(pcmbuf_init);
module_exit(pcmbuf_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: DMA buffer with a sine tone for the Q6");
