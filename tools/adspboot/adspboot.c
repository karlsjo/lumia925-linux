// SPDX-License-Identifier: GPL-2.0
/*
 * adspboot: Lumia 925 audio bring-up test. Boots the MSM8960 LPASS Q6 (audio DSP) with the phone's
 * own Windows firmware (qcadsp8960.mbn) through TrustZone PAS, like Windows' qcpil8960.sys.
 *   firmware: ELF, loads at 0x8DA00000..0x8E1B0000 (+ a TCM segment at 0x28400000 without data,
 *             which qcom_mdt_load() would reject as "outside memory range", hence this loader)
 *   PAS id 1 = Q6 (downstream pil-q6v4)
 * rmmod shuts the DSP down again. Debug only.
 */
#include <linux/dma-mapping.h>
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

static char *fw_name = "qcadsp8960.mbn";
module_param(fw_name, charp, 0444);
static uint pas_id = 1;
module_param(pas_id, uint, 0444);
static ulong mem_base = 0x8da00000;
module_param(mem_base, ulong, 0444);
static ulong mem_size = 0x7b0000;
module_param(mem_size, ulong, 0444);

static struct platform_device *pdev;
static bool booted;

static int load_segments(struct device *dev, const struct firmware *fw)
{
	const struct elf32_hdr *eh = (const void *)fw->data;
	const struct elf32_phdr *ph;
	void *mem;
	int i;

	if (fw->size < sizeof(*eh) || memcmp(eh->e_ident, ELFMAG, SELFMAG))
		return -EINVAL;
	ph = (const void *)(fw->data + eh->e_phoff);

	mem = memremap(mem_base, mem_size, MEMREMAP_WC);
	if (!mem)
		return -ENOMEM;

	for (i = 0; i < eh->e_phnum; i++) {
		u32 pa = ph[i].p_paddr, fsz = ph[i].p_filesz, msz = ph[i].p_memsz;

		if (ph[i].p_type != PT_LOAD || !msz)
			continue;
		if ((ph[i].p_flags & MDT_TYPE_MASK) == MDT_TYPE_HASH)
			continue;
		if (pa < mem_base || pa + msz > mem_base + mem_size) {
			if (!fsz) {
				dev_info(dev, "seg %d @0x%08x (%u bytes, no data) outside region: skipped\n",
					 i, pa, msz);
				continue;
			}
			dev_err(dev, "seg %d @0x%08x outside region\n", i, pa);
			memunmap(mem);
			return -EINVAL;
		}
		if (ph[i].p_offset + fsz > fw->size) {
			dev_err(dev, "seg %d truncated in file\n", i);
			memunmap(mem);
			return -EINVAL;
		}
		memcpy(mem + (pa - mem_base), fw->data + ph[i].p_offset, fsz);
		if (msz > fsz)
			memset(mem + (pa - mem_base) + fsz, 0, msz - fsz);
		dev_info(dev, "seg %d @0x%08x file %u mem %u loaded\n", i, pa, fsz, msz);
	}
	memunmap(mem);
	return 0;
}

static int __init adspboot_init(void)
{
	const struct firmware *fw;
	struct device *dev;
	size_t mlen;
	void *meta;
	int ret;

	if (!qcom_scm_is_available())
		return -EPROBE_DEFER;

	pdev = platform_device_register_simple("adspboot", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	dev = &pdev->dev;
	dma_coerce_mask_and_coherent(dev, DMA_BIT_MASK(32));

	dev_info(dev, "PAS %u supported: %d\n", pas_id, qcom_scm_pas_supported(pas_id));

	ret = request_firmware(&fw, fw_name, dev);
	if (ret)
		goto err_dev;

	meta = qcom_mdt_read_metadata(fw, &mlen, fw_name, dev);
	if (IS_ERR(meta)) {
		ret = PTR_ERR(meta);
		goto err_fw;
	}
	ret = qcom_scm_pas_init_image(pas_id, meta, mlen, NULL);
	kfree(meta);
	dev_info(dev, "init_image (%zu bytes metadata): %d\n", mlen, ret);
	if (ret)
		goto err_fw;

	ret = load_segments(dev, fw);
	if (ret)
		goto err_fw;

	ret = qcom_scm_pas_auth_and_reset(pas_id);
	dev_info(dev, "auth_and_reset: %d\n", ret);
	if (ret)
		goto err_fw;
	booted = true;
	release_firmware(fw);
	return 0;

err_fw:
	release_firmware(fw);
err_dev:
	platform_device_unregister(pdev);
	return ret;
}

static void __exit adspboot_exit(void)
{
	if (booted)
		pr_info("adspboot: shutdown: %d\n", qcom_scm_pas_shutdown(pas_id));
	platform_device_unregister(pdev);
}

module_init(adspboot_init);
module_exit(adspboot_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lumia 925 debug: boot the LPASS Q6 DSP via TrustZone PAS");
MODULE_IMPORT_NS("QCOM_SCM");
