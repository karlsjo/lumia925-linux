// SPDX-License-Identifier: GPL-2.0
/*
 * mssboot: Lumia 925 modem bring-up test. Boots the two MSM8960 modem (MSS) Hexagon Q6 cores with the
 * phone's own Windows firmware through TrustZone PAS, in the order of downstream pil-q6v4
 * ("modem" depends on "modem_fw"):
 *   1. modem FW Q6: qcdsp1v28960.mbn, PAS 5 (PAS_MODEM_FW), 0x8D400000 + 6 MB  (ACPI \_SB.AMSS RMEM)
 *   2. modem SW Q6: qcdsp28960.mbn,   PAS 4 (PAS_MODEM_SW), 0x89000000 + 68 MB
 * Supplies (S7, S8, L27, L28) are always-on in the DT (modem/mk-modem-dtb.py).
 * rmmod shuts both down again (SW first). Debug only.
 */
#include <linux/elf.h>
#include <linux/firmware.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <linux/soc/qcom/mdt_loader.h>

#define MDT_TYPE_MASK	(7 << 24)
#define MDT_TYPE_HASH	(2 << 24)

struct q6img {
	const char *name;
	const char *fw;
	u32 pas_id;
	phys_addr_t base;
	size_t size;
	bool booted;
};

static struct q6img imgs[] = {
	{ "modem_fw", "qcdsp1v28960.mbn", 5, 0x8d400000, 0x600000 },
	{ "modem_sw", "qcdsp28960.mbn",   4, 0x89000000, 0x4400000 },
};

/* 1 = only the FW core (debug), 2 = both */
static uint cores = 2;
module_param(cores, uint, 0444);

static struct platform_device *pdev;

static int load_segments(struct device *dev, struct q6img *im, const struct firmware *fw)
{
	const struct elf32_hdr *eh = (const void *)fw->data;
	const struct elf32_phdr *ph;
	void *mem;
	int i, n = 0;

	if (fw->size < sizeof(*eh) || memcmp(eh->e_ident, ELFMAG, SELFMAG))
		return -EINVAL;
	ph = (const void *)(fw->data + eh->e_phoff);

	mem = memremap(im->base, im->size, MEMREMAP_WC);
	if (!mem)
		return -ENOMEM;

	for (i = 0; i < eh->e_phnum; i++) {
		u32 pa = ph[i].p_paddr, fsz = ph[i].p_filesz, msz = ph[i].p_memsz;

		if (ph[i].p_type != PT_LOAD || !msz)
			continue;
		if ((ph[i].p_flags & MDT_TYPE_MASK) == MDT_TYPE_HASH)
			continue;
		if (pa < im->base || pa + msz > im->base + im->size) {
			dev_err(dev, "%s: seg %d @0x%08x+%u outside region\n", im->name, i, pa, msz);
			memunmap(mem);
			return -EINVAL;
		}
		if (ph[i].p_offset + fsz > fw->size) {
			dev_err(dev, "%s: seg %d truncated in file\n", im->name, i);
			memunmap(mem);
			return -EINVAL;
		}
		memcpy(mem + (pa - im->base), fw->data + ph[i].p_offset, fsz);
		if (msz > fsz)
			memset(mem + (pa - im->base) + fsz, 0, msz - fsz);
		n++;
	}
	memunmap(mem);
	dev_info(dev, "%s: %d segments loaded\n", im->name, n);
	return 0;
}

static int boot_one(struct device *dev, struct q6img *im)
{
	const struct firmware *fw;
	size_t mlen;
	void *meta;
	int ret;

	dev_info(dev, "%s: PAS %u supported: %d\n", im->name, im->pas_id,
		 qcom_scm_pas_supported(im->pas_id));
	ret = request_firmware(&fw, im->fw, dev);
	if (ret)
		return ret;

	meta = qcom_mdt_read_metadata(fw, &mlen, im->fw, dev);
	if (IS_ERR(meta)) {
		ret = PTR_ERR(meta);
		goto out;
	}
	ret = qcom_scm_pas_init_image(im->pas_id, meta, mlen, NULL);
	kfree(meta);
	dev_info(dev, "%s: init_image (%zu bytes metadata): %d\n", im->name, mlen, ret);
	if (ret)
		goto out;

	ret = load_segments(dev, im, fw);
	if (ret)
		goto out;

	ret = qcom_scm_pas_auth_and_reset(im->pas_id);
	dev_info(dev, "%s: auth_and_reset: %d\n", im->name, ret);
	if (!ret)
		im->booted = true;
out:
	release_firmware(fw);
	return ret;
}

static void shutdown_all(void)
{
	int i;

	for (i = ARRAY_SIZE(imgs) - 1; i >= 0; i--) {
		if (!imgs[i].booted)
			continue;
		pr_info("mssboot: %s shutdown: %d\n", imgs[i].name, qcom_scm_pas_shutdown(imgs[i].pas_id));
		imgs[i].booted = false;
	}
}

static int __init mssboot_init(void)
{
	int i, ret = 0;

	if (!qcom_scm_is_available())
		return -EPROBE_DEFER;

	pdev = platform_device_register_simple("mssboot", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);

	for (i = 0; i < ARRAY_SIZE(imgs) && i < cores; i++) {
		ret = boot_one(&pdev->dev, &imgs[i]);
		if (ret)
			break;
	}
	if (ret) {
		shutdown_all();
		platform_device_unregister(pdev);
	}
	return ret;
}

static void __exit mssboot_exit(void)
{
	shutdown_all();
	platform_device_unregister(pdev);
}

module_init(mssboot_init);
module_exit(mssboot_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: boot the MSM8960 modem Q6 cores via TrustZone PAS");
MODULE_IMPORT_NS("QCOM_SCM");
