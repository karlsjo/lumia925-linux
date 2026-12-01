// SPDX-License-Identifier: GPL-2.0
/*
 * tablaprobe: Lumia 925 audio bring-up test. Binds to the WCD9310 (Tabla) SLIMbus devices
 * (manufacturer 0x217, product 0x60) and reads the codec's chip ID registers over SLIMbus value
 * elements, like the downstream wcd9xxx driver: register r = value element 0x800 + r.
 *   WCD9XXX_A_CHIP_CTL 0x000, CHIP_STATUS 0x001, CHIP_ID_BYTE_0..3 0x004..0x007, CHIP_VERSION 0x008
 * Debug only.
 */
#include <linux/module.h>
#include <linux/slimbus.h>

#define TABLA_REG_OFFSET	0x800

static int tablaprobe_probe(struct slim_device *sdev)
{
	static const u16 regs[] = { 0x000, 0x001, 0x004, 0x005, 0x006, 0x007, 0x008 };
	u8 laddr;
	int i, ret;

	ret = slim_get_logical_addr(sdev);
	dev_info(&sdev->dev, "tablaprobe: e_addr %x:%x:%x:%x laddr ret=%d laddr=0x%x\n",
		 sdev->e_addr.manf_id, sdev->e_addr.prod_code, sdev->e_addr.dev_index,
		 sdev->e_addr.instance, ret, sdev->laddr);
	if (ret)
		return 0;
	laddr = sdev->laddr;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = slim_readb(sdev, TABLA_REG_OFFSET + regs[i]);
		dev_info(&sdev->dev, "tablaprobe: reg 0x%03x = %s0x%02x\n", regs[i],
			 ret < 0 ? "ERROR " : "", ret < 0 ? -ret : ret);
	}
	return 0;
}

static void tablaprobe_remove(struct slim_device *sdev)
{
}

static const struct slim_device_id tablaprobe_id[] = {
	{ 0x217, 0x60, 0x0, 0x0 },
	{ 0x217, 0x60, 0x1, 0x0 },
	{ }
};
MODULE_DEVICE_TABLE(slim, tablaprobe_id);

static struct slim_driver tablaprobe_driver = {
	.driver.name = "tablaprobe",
	.probe = tablaprobe_probe,
	.remove = tablaprobe_remove,
	.id_table = tablaprobe_id,
};
module_slim_driver(tablaprobe_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: read WCD9310 chip ID over SLIMbus");
