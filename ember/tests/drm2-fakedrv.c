/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: drm618_i915_glue.c, drm618_i915_module.c and drm2-i915-attach.c of this tree, the
 * layer headers, drm_drv.c and drm_file.c of dist618 (what the stub open of a node needs from a driver); the GPL original was
 * not read.
 *
 * A stand-in for the pci_driver of the i915 driver, for the guest that has no Intel display: it registers an id table with
 * the display function of qemu (std VGA 1234:1111, virtio-vga 1af4:1050) and its probe says what it was given and
 * answers with the Linux errno of the module property result (default 0), so that the autoconfiguration glue of
 * i915drm618 gets its function from the console driver, probes, and undoes, on the paths of the real driver.
 * modload -i result=-19 /root/i915fake618.kmod: a probe that fails.  Load it before i915drm618.
 *
 * modload -i spin=20 /root/i915fake618.kmod: the probe waits 20 s without sleeping first (the attach must not hold the kernel lock meanwhile).
 * modload -i platform=1200 /root/i915fake618.kmod: the id table carries a description with that graphics version, so that the checks before the
 * probe of i915drm618 run on the display function of the guest (which is none that they let through).
 *
 * A probe that succeeds makes a DRM device of its own (no modes, no GEM) in the place where the driver keeps its device, so that
 * the primary node exists and a client can open it, as the glue expects; the structure is the size of the driver's (zeroed:
 * the display pointer is NULL, so the line of the success has nothing to say about outputs).
 */
#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/module.h>
#include <sys/systm.h>

#include <prop/proplib.h>

#include <linux/pci.h>

#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_managed.h>

#include "i915_drv.h"

MODULE(MODULE_CLASS_MISC, i915fake618, "drmkms618");

static int fake_result, fake_spin;

/* the description of the driver that the checks before the probe read: the version of the property platform */
static union {
	struct intel_device_info	info;
	uint8_t				raw[sizeof(struct intel_device_info)];
} fake_info;

static struct pci_device_id fake_ids[] = {
	{ .vendor = 0x1234, .device = 0x1111, .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID },
	{ .vendor = 0x1af4, .device = 0x1050, .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID },
	{ 0 }
};

/* a client opens the node through the stub: the driver must have file operations */
static const struct file_operations fake_fops = {
	.open = drm_open,
	.release = drm_release,
	.unlocked_ioctl = drm_ioctl,
	.poll = drm_poll,
	.read = drm_read,
	.llseek = noop_llseek,
	.fop_flags = FOP_UNSIGNED_OFFSET,
};

static const struct drm_driver fake_drm_driver = {
	.fops = &fake_fops,
	.name = "i915fake618",
	.desc = "stand-in for the i915 driver",
	.major = 1,
};

static int
fake_probe(struct pci_dev *pdev, const struct pci_device_id *ent __unused)
{
	struct drm_i915_private *priv;
	int error;

	printf("i915fake618: probe of %04x:%04x, result %d\n", pdev->vendor, pdev->device, fake_result);
	if (fake_spin > 0) {
		/* a probe that waits on the device without sleeping, as one that polls a register does */
		int i;

		for (i = 0; i < fake_spin * 1000; i++)
			DELAY(1000);
		printf("i915fake618: waited %d s in the probe\n", fake_spin);
	}
	if (fake_result != 0)
		return fake_result;
	priv = devm_drm_dev_alloc(pdev->pd_dev, &fake_drm_driver, struct drm_i915_private, drm);
	if (IS_ERR(priv))
		return PTR_ERR(priv);
	error = drm_dev_register(&priv->drm, 0);
	if (error != 0)
		return error;			/* the device of devm_drm_dev_alloc goes with the device, as in the driver */
	pci_set_drvdata(pdev, priv);
	printf("i915fake618: drm device registered, primary minor %d\n", priv->drm.primary->index);
	return 0;
}

static void
fake_remove(struct pci_dev *pdev)
{
	struct drm_i915_private *priv = pci_get_drvdata(pdev);

	printf("i915fake618: remove of %04x:%04x\n", pdev->vendor, pdev->device);
	if (priv != NULL) {
		pci_set_drvdata(pdev, NULL);
		drm_dev_unregister(&priv->drm);	/* no put: i915_pci_remove has none, the devres of the device gives the last reference back */
	}
}

static void
fake_shutdown(struct pci_dev *pdev)
{

	printf("i915fake618: shutdown of %04x:%04x\n", pdev->vendor, pdev->device);
}

static struct pci_driver fake_drv = {
	.name = "i915fake618",
	.id_table = fake_ids,
	.probe = fake_probe,
	.remove = fake_remove,
	.shutdown = fake_shutdown,
};

static int
i915fake618_modcmd(modcmd_t cmd, void *arg)
{
	int32_t v;

	switch (cmd) {
	case MODULE_CMD_INIT:
		fake_result = fake_spin = 0;
		if (arg != NULL && prop_dictionary_get_int32(arg, "spin", &v))
			fake_spin = v;
		if (arg != NULL && prop_dictionary_get_int32(arg, "result", &v))
			fake_result = v;
		if (arg != NULL && prop_dictionary_get_int32(arg, "platform", &v)) {
			struct intel_runtime_info *rt = (void *)(fake_info.raw + offsetof(struct intel_device_info, __runtime));
			unsigned i;

			rt->graphics.ip.ver = v / 100;
			rt->graphics.ip.rel = v % 100;
			for (i = 0; fake_ids[i].vendor != 0; i++)
				fake_ids[i].driver_data = (unsigned long)&fake_info.info;
		}
		return -pci_register_driver(&fake_drv);
	case MODULE_CMD_FINI:
		pci_unregister_driver(&fake_drv);
		return 0;
	default:
		return ENOTTY;
	}
}
