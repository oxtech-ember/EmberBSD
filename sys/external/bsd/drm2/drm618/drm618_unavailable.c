/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
/*
 * Own implementation.  Sources read: the calls in dist618/drm/i915 (display/intel_vga.c, i915_switcheroo.c,
 * display/intel_display_driver.c, display/intel_audio.c, display/intel_hdcp.c, display/intel_hdmi.c,
 * display/intel_dp_aux.c, display/intel_crtc.c, i915_driver.c) and what they do with the results, the layer headers, and
 * pci_set_powerstate(9) of NetBSD (BSD); the GPL original was not read.
 *
 * General Linux interfaces that this system has nothing behind: each answers as its declaration allows and what the
 * calling code of the driver treats as "not there" (checked against the callers), and says so once on the console
 * (drm618_refused.h): the answer is never a success that did nothing.
 *
 *   vga_client_register             -ENODEV: "no part in VGA arbitration", which intel_vga_register reads as a secondary
 *                                   controller and goes on; vga_client_unregister then has nothing to undo
 *   vga_get_uninterruptible         0, said: the legacy resources are taken with no competitor (no other VGA client takes part
 *                                   here, the second graphics card of a hybrid machine is not in play); vga_put is the layer's
 *   vga_switcheroo_*                no second GPU takes part: probe_defer false, register_client -ENODEV (the driver
 *                                   writes "Failed to register vga switcheroo" and goes on), unregister has nothing to undo
 *   component_add_typed             -ENODEV: the audio and HDCP components of Linux have no counterpart (the driver goes on with
 *                                   "reduced functionality", HDMI audio through the HDA codec and HDCP via the component
 *                                   are not available); component_del of what was never added is said
 *   device_link_add                 NULL (Linux's failure), device_link_remove has nothing to undo
 *   cec_notifier_set_phys_addr      a call with no notifier (the only one possible: no CEC notifier is made) is nothing
 *   cpu_latency_qos_*               the request is kept (add, update, remove, active) and the latency of the C states is NOT
 *                                   limited: said once; the AUX channel and the vblank waits of the driver run without it
 *   mipi_dsi_*                      -ENODEV: no DSI host (the DSI panels of tablets are not on this platform)
 *   drm_connector_attach_...        -EOPNOTSUPP: no content protection property, so HDCP cannot be asked for (intel_hdcp_init reads the
 *                                   error and goes on without it); drm_hdcp_check_ksvs_revoked says 0 revoked, as Linux does when it
 *                                   has no revocation list (SRM) file, and says so; drm_hdcp_update_content_protection is said
 *   perfmon_capable                 false, the privilege is for the privileged and nobody is here (the caller's error is its own)
 *   pci_d3cold_enable, _disable     the control of D3cold of the root port is not done (said once)
 *   pci_set_power_state             real: the PCI power management register through pci_set_powerstate (D0 to D3hot);
 *                                   a device without the capability is always in D0 (D0 is 0, a lower power state -EIO)
 */

#include <sys/cdefs.h>
#include <sys/param.h>
#include <sys/systm.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#include <linux/errno.h>
#include <linux/pci.h>
#include <linux/pm_qos.h>
#include <linux/vgaarb.h>

#include <drm/display/drm_hdcp_helper.h>
#include <drm/drm_mipi_dsi.h>

#include <drm618_refused.h>
#include <i915drm618_compat.h>
#include <i915drm618_dev.h>

/* ---- VGA ------------------------------------------------------------------------------ */

int
vga_client_register(struct pci_dev *pdev __unused, unsigned int (*set_decode)(struct pci_dev *, bool) __unused)
{

	DRM618_REFUSE("no VGA arbitration: the device takes no part in it");
	return -ENODEV;
}

void
vga_client_unregister(struct pci_dev *pdev __unused)
{

	/* it was never registered (vga_client_register said so): nothing to undo */
}

int
vga_get_uninterruptible(struct pci_dev *pdev __unused, unsigned int rsrc __unused)
{

	DRM618_NOTE("the legacy VGA resources are taken with no competitor: no other VGA client takes part");
	return 0;
}

int
vga_switcheroo_client_probe_defer(struct pci_dev *pdev __unused)
{

	DRM618_NOTE("no second GPU takes part in switching: the probe is not deferred");
	return 0;
}

int
vga_switcheroo_register_client(struct pci_dev *pdev __unused, const struct vga_switcheroo_client_ops *ops __unused,
    bool driver_power_control __unused)
{

	DRM618_REFUSE("no GPU switching: no second GPU takes part");
	return -ENODEV;
}

void
vga_switcheroo_unregister_client(struct pci_dev *pdev __unused)
{

	/* never registered: nothing to undo */
}

/* ---- components, device links, CEC -------------------------------------------------------- */

int
component_add_typed(struct device *dev __unused, const struct component_ops *ops __unused, int type __unused)
{

	DRM618_REFUSE("no component framework: the audio and HDCP components of the driver are not available");
	return -ENODEV;
}

void
component_del(struct device *dev __unused, const struct component_ops *ops __unused)
{

	DRM618_REFUSE("a component that was never added is deleted");
}

struct device_link *
device_link_add(struct device *consumer __unused, struct device *supplier __unused, u32 flags __unused)
{

	DRM618_REFUSE("no device links");
	return NULL;
}

void
device_link_remove(void *consumer __unused, struct device *supplier __unused)
{

	/* none was made: nothing to undo */
}

void
cec_notifier_set_phys_addr(struct cec_notifier *n, u16 pa __unused)
{

	if (n == NULL)
		return;		/* no CEC notifier is made here: the only call there is */
	DRM618_REFUSE("a CEC notifier that this system does not make");
}

/* ---- CPU latency and PCI power ------------------------------------------------------------- */

/* the flag of an active request is the one byte of the layer's struct pm_qos_request */
void
cpu_latency_qos_add_request(struct pm_qos_request *req, int value __unused)
{

	DRM618_NOTE("the latency of the C states is not limited: the requests are kept and have no effect");
	req->dummy = 1;
}

void
cpu_latency_qos_update_request(struct pm_qos_request *req, int value __unused)
{

	if (req->dummy == 0)
		DRM618_REFUSE("the update of a CPU latency request that is not active");
}

void
cpu_latency_qos_remove_request(struct pm_qos_request *req)
{

	if (req->dummy == 0) {
		DRM618_REFUSE("the removal of a CPU latency request that is not active");
		return;
	}
	req->dummy = 0;
}

bool
cpu_latency_qos_request_active(struct pm_qos_request *req)
{

	return req->dummy != 0;
}

void
pci_d3cold_disable(struct pci_dev *pdev __unused)
{

	DRM618_REFUSE("the control of D3cold is not done");
}

void
pci_d3cold_enable(struct pci_dev *pdev __unused)
{

	DRM618_REFUSE("the control of D3cold is not done");
}

int
pci_set_power_state(struct pci_dev *pdev, int state)
{
	const struct pci_attach_args *pa = &pdev->pd_pa;
	int error;

	if (state < 0 || state > 3)		/* D0, D1, D2, D3hot */
		return -EINVAL;
	if (pci_get_capability(pa->pa_pc, pa->pa_tag, PCI_CAP_PWRMGMT, NULL, NULL) == 0)
		return state == 0 ? 0 : -EIO;
	error = pci_set_powerstate(pa->pa_pc, pa->pa_tag, state);
	return error == 0 ? 0 : -error;
}

/* ---- MIPI DSI -------------------------------------------------------------------------------- */

int
mipi_dsi_compression_mode(struct mipi_dsi_device *dsi __unused, bool enable __unused)
{

	DRM618_REFUSE("no MIPI DSI host");
	return -ENODEV;
}

int
mipi_dsi_dcs_nop(struct mipi_dsi_device *dsi __unused)
{

	DRM618_REFUSE("no MIPI DSI host");
	return -ENODEV;
}

int
mipi_dsi_set_maximum_return_packet_size(struct mipi_dsi_device *dsi __unused, u16 value __unused)
{

	DRM618_REFUSE("no MIPI DSI host");
	return -ENODEV;
}

int
mipi_dsi_picture_parameter_set(struct mipi_dsi_device *dsi __unused,
    const struct drm_dsc_picture_parameter_set *pps __unused)
{

	DRM618_REFUSE("no MIPI DSI host");
	return -ENODEV;
}

ssize_t
mipi_dsi_dcs_read(struct mipi_dsi_device *dsi __unused, u8 cmd __unused, void *data __unused, size_t len __unused)
{

	DRM618_REFUSE("no MIPI DSI host");
	return -ENODEV;
}

ssize_t
mipi_dsi_dcs_write(struct mipi_dsi_device *dsi __unused, u8 cmd __unused, const void *data __unused,
    size_t len __unused)
{

	DRM618_REFUSE("no MIPI DSI host");
	return -ENODEV;
}

/* ---- HDCP helpers, privilege ---------------------------------------------------------------- */

int
drm_connector_attach_content_protection_property(struct drm_connector *connector __unused,
    bool hdcp_content_type __unused)
{

	DRM618_REFUSE("no content protection property: HDCP cannot be asked for");
	return -EOPNOTSUPP;
}

int
drm_hdcp_check_ksvs_revoked(struct drm_device *dev __unused, u8 *ksvs __unused, u32 ksv_count __unused)
{

	DRM618_NOTE("no list of revoked keys (SRM): none is revoked, as Linux answers without its file");
	return 0;
}

void
drm_hdcp_update_content_protection(struct drm_connector *connector __unused, u64 val __unused)
{

	DRM618_REFUSE("no content protection property to update");
}

bool
perfmon_capable(void)
{

	return false;
}
