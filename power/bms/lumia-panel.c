// SPDX-License-Identifier: GPL-2.0
/*
 * lumia-panel: put the Lumia 925 AMOLED command-mode panel to sleep and stop the display refresh
 * that UEFI left running (Linux only has efifb, no MDP/DSI driver).
 *
 * What UEFI leaves behind (read from the hardware, 2026-12-01):
 *  - MDP4.3 at 0x05100000: RGB1 pipe scans the efifb buffer (0x80400000) into overlay 0, direct out
 *    to DSI command mode. Register 0x100 (= 0xa008015f) bit 19 enables the TE-synchronised automatic
 *    refresh: clearing it stops the 60 Hz frame transfers, setting it resumes them.
 *  - DSI at 0x04700000 in command mode (CTRL 0x1f5), CMD_DMA_CTRL 0x14000000 = embedded headers + LP.
 * Commands are sent like msm-3.0 mipi_dsi_host.c (Code Aurora): 4-byte packet headers in a DMA
 * buffer, DMA_BASE 0x044 / DMA_LEN 0x048 / TRIG_DMA 0x08c, done = INTR_CTRL 0x10c bit 0.
 *
 *   echo off > /sys/kernel/debug/lumia-panel   refresh off, DCS 0x28 display off + 0x10 sleep in
 *   echo on  > /sys/kernel/debug/lumia-panel   DCS 0x11 sleep out, 120 ms, 0x29 display on, refresh on
 *   echo "dcs 0xNN" > ...                      single DCS short write (debug)
 *   cat /sys/kernel/debug/lumia-panel           state and a few registers
 */
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>

#define MDP_PHYS		0x05100000
#define MDP_SYNC_CFG_0		0x100
#define MDP_SYNC_REFRESH_EN	BIT(19)
#define DSI_PHYS		0x04700000
#define DSI_CTRL		0x000
#define DSI_STATUS0		0x004
#define DSI_CMD_DMA_CTRL	0x038
#define DSI_DMA_BASE		0x044
#define DSI_DMA_LEN		0x048
#define DSI_TRIG_DMA		0x08c
#define DSI_INTR_CTRL		0x10c
#define DSI_INTR_CMD_DMA_DONE	BIT(0)

#define HDR_LAST		BIT(31)
#define DTYPE_DCS_WRITE		0x05

static void __iomem *mdp, *dsi;
static struct platform_device *pdev;
static u32 *buf;
static dma_addr_t buf_dma;
static struct dentry *dent;
static DEFINE_MUTEX(lock);
static bool panel_off;
static u32 saved_sync;
static int last_err;

/* send n DCS short writes (no parameter) in one DMA transfer */
static int dcs_send(const u8 *cmds, int n)
{
	u32 v;
	int i, ret;

	for (i = 0; i < n; i++)
		buf[i] = (DTYPE_DCS_WRITE << 16) | cmds[i] | (i == n - 1 ? HDR_LAST : 0);
	wmb();
	/* clear a stale DMA-done status (write-1-to-clear, keep the enable bits) */
	writel(readl(dsi + DSI_INTR_CTRL) | DSI_INTR_CMD_DMA_DONE, dsi + DSI_INTR_CTRL);
	writel(buf_dma, dsi + DSI_DMA_BASE);
	writel(n * 4, dsi + DSI_DMA_LEN);
	wmb();
	writel(1, dsi + DSI_TRIG_DMA);
	ret = readl_poll_timeout(dsi + DSI_INTR_CTRL, v, v & DSI_INTR_CMD_DMA_DONE, 100, 200000);
	writel(readl(dsi + DSI_INTR_CTRL) | DSI_INTR_CMD_DMA_DONE, dsi + DSI_INTR_CTRL);
	pr_info("lumia-panel: dcs %*ph: %d (status0 %08x)\n", n, cmds, ret, readl(dsi + DSI_STATUS0));
	last_err = ret;
	return ret;
}

static int do_off(void)
{
	static const u8 off_cmds[] = { 0x28, 0x10 };	/* display off, enter sleep */
	u32 v;
	int ret;

	if (panel_off)
		return 0;
	v = readl(mdp + MDP_SYNC_CFG_0);
	saved_sync = v;
	writel(v & ~MDP_SYNC_REFRESH_EN, mdp + MDP_SYNC_CFG_0);
	msleep(40);			/* let the frame in flight finish (60 Hz) */
	ret = dcs_send(off_cmds, 2);
	if (ret) {			/* undo: resume refresh */
		writel(saved_sync, mdp + MDP_SYNC_CFG_0);
		return ret;
	}
	msleep(120);
	panel_off = true;
	return 0;
}

static int do_on(void)
{
	static const u8 sleep_out = 0x11, disp_on = 0x29;
	int ret;

	if (!panel_off)
		return 0;
	ret = dcs_send(&sleep_out, 1);
	msleep(120);
	ret |= dcs_send(&disp_on, 1);
	writel(saved_sync | MDP_SYNC_REFRESH_EN, mdp + MDP_SYNC_CFG_0);
	panel_off = false;
	return ret;
}

static int show(struct seq_file *s, void *unused)
{
	seq_printf(s, "panel %s  last_err %d\n", panel_off ? "off" : "on", last_err);
	seq_printf(s, "mdp sync_cfg0 %08x  dsi ctrl %08x status0 %08x cmd_dma_ctrl %08x intr %08x\n",
		   readl(mdp + MDP_SYNC_CFG_0), readl(dsi + DSI_CTRL), readl(dsi + DSI_STATUS0),
		   readl(dsi + DSI_CMD_DMA_CTRL), readl(dsi + DSI_INTR_CTRL));
	return 0;
}

static int open_fn(struct inode *inode, struct file *file)
{
	return single_open(file, show, NULL);
}

static ssize_t write_fn(struct file *f, const char __user *ubuf, size_t len, loff_t *off)
{
	char b[32];
	unsigned int c;
	u8 cmd;
	int ret;

	if (len >= sizeof(b) || copy_from_user(b, ubuf, len))
		return -EINVAL;
	b[len] = 0;
	mutex_lock(&lock);
	if (sysfs_streq(b, "off")) {
		ret = do_off();
	} else if (sysfs_streq(b, "on")) {
		ret = do_on();
	} else if (sscanf(b, "dcs %i", &c) == 1 && c < 0x100) {
		cmd = c;
		ret = dcs_send(&cmd, 1);
	} else {
		ret = -EINVAL;
	}
	mutex_unlock(&lock);
	return ret ? ret : len;
}

static const struct file_operations fops = {
	.owner = THIS_MODULE, .open = open_fn, .read = seq_read, .llseek = seq_lseek,
	.release = single_release, .write = write_fn,
};

static int __init lumia_panel_init(void)
{
	int ret;

	pdev = platform_device_register_simple("lumia-panel-dma", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	ret = dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (ret)
		goto err_pdev;
	buf = dma_alloc_coherent(&pdev->dev, PAGE_SIZE, &buf_dma, GFP_KERNEL);
	if (!buf) {
		ret = -ENOMEM;
		goto err_pdev;
	}
	/* not request_mem_region: nothing in Linux owns MDP/DSI, keep it that way */
	mdp = ioremap(MDP_PHYS, 0x1000);
	dsi = ioremap(DSI_PHYS, 0x1000);
	if (!mdp || !dsi) {
		ret = -ENOMEM;
		goto err_map;
	}
	dent = debugfs_create_file("lumia-panel", 0600, NULL, NULL, &fops);
	pr_info("lumia-panel: dma buf %pad, sync_cfg0 %08x dsi ctrl %08x\n", &buf_dma,
		readl(mdp + MDP_SYNC_CFG_0), readl(dsi + DSI_CTRL));
	return 0;

err_map:
	if (mdp)
		iounmap(mdp);
	if (dsi)
		iounmap(dsi);
	dma_free_coherent(&pdev->dev, PAGE_SIZE, buf, buf_dma);
err_pdev:
	platform_device_unregister(pdev);
	return ret;
}

static void __exit lumia_panel_exit(void)
{
	debugfs_remove(dent);
	mutex_lock(&lock);
	do_on();
	mutex_unlock(&lock);
	iounmap(mdp);
	iounmap(dsi);
	dma_free_coherent(&pdev->dev, PAGE_SIZE, buf, buf_dma);
	platform_device_unregister(pdev);
}

module_init(lumia_panel_init);
module_exit(lumia_panel_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925: command-mode panel sleep + MDP refresh stop (UEFI-initialised display)");
