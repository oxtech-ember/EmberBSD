# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 EmberBSD contributors.
#
# The i915 driver of Linux 6.18 (dist618/drm/i915) on the Linux 6.18 DRM core
# layer: the working set for Arrow Lake 8086:7d67 (drm618/files.i915drm618) as a
# kernel module.  Not part of the default module set, not connected to any
# kernel configuration; build with
#	nbmake-<arch> -C sys/modules/i915drm618 dependall
# in the configuration GENERIC_ARL_DRM618.  The module needs the modules of the
# 6.18 core (drmkms618, drmkms618_sched, drmkms618_ttm; modload them first).
# drm618/tools/unresolved618.sh checks that nothing is left undefined (the
# expected list is empty).  The device is i915kms, a child of genfb (see
# drm618/README, "Glue of the module i915drm618"); modload -i/-b/-s name=value
# sets the parameters of the driver.  Do not load it together with the test
# module drmkms618_test: both define the same layer files.

.include "../Makefile.inc"

KMOD=	i915drm618
IOCONF=	i915drm618.ioconf

.PATH:	${S}/external/bsd/drm2/drm618
.PATH:	${S}/external/bsd/drm2/dist618/drm/i915/.
.PATH:	${S}/external/bsd/drm2/dist618/drm/i915/display
.PATH:	${S}/external/bsd/drm2/dist618/drm/i915/gem
.PATH:	${S}/external/bsd/drm2/dist618/drm/i915/gt
.PATH:	${S}/external/bsd/drm2/dist618/drm/i915/gt/uc
.PATH:	${S}/external/bsd/drm2/dist618/drm/i915/soc

.include "../drmkms618/Makefile.inc"

# the include path of the driver: its own directory, as in its Makefile
# (the shadow headers of the layer and a few sources name headers of the subdirectories without a path)
.for d in . display gem gt gt/uc soc
CPPFLAGS+=	-I${S}/external/bsd/drm2/dist618/drm/i915/${d}
.endfor
CPPFLAGS+=	-include ${S}/external/bsd/drm2/drm618/include/i915drm618_prefix.h

# The standard probe failure injection of the driver (the parameter inject_probe_failure: fail at the Nth check point of
# the probe) is under the debug option of the driver, CONFIG_DRM_I915_DEBUG, which the import cannot separate from the rest
# (the same option gates BUG_ON in intel_wakeref.h, i915_sw_fence.c and i915_memcpy.c without a patch of the sources).  In the
# layer BUG_ON is a panic with the file and the line (asm/bug.h).  The option does not turn on GEM_BUG_ON (that is
# CONFIG_DRM_I915_DEBUG_GEM, not set).  It also makes the default GuC log verbose and builds the dead CT worker of the GuC.
# So: off in GENERIC_ARL_DRM618 (nothing of this in the module for a machine), on in GENERIC_ARL_DRM618_DEBUG; nbmake
# I915_DEBUG=yes (or =no) overrides.  Without it inject_probe_failure is not a parameter: modload refuses it, said.
.if !defined(I915_DEBUG)
.if ${EMBER_KERNEL_CONFIG:U} == "GENERIC_ARL_DRM618_DEBUG"
I915_DEBUG=	yes
.else
I915_DEBUG=	no
.endif
.endif
.if ${I915_DEBUG} == "yes"
CPPFLAGS+=	-DCONFIG_DRM_I915_DEBUG=1
.endif

WARNS=	3

# Own code.  The first and the last object hold the ends of the table of the parameters (drm618_i915_params_head.c): their
# place in the list matters.
SRCS+=	drm618_i915_params_head.c
SRCS+=	drm618_i915_layer.c
SRCS+=	drm618_i915_checks.c
SRCS+=	drm618_i915_glue.c
SRCS+=	drm618_i915_module.c

# Linux 6.18 files (dist618/drm/i915): the lines of drm618/files.i915drm618.
SRCS+=	dvo_ch7017.c
SRCS+=	dvo_ch7xxx.c
SRCS+=	dvo_ivch.c
SRCS+=	dvo_ns2501.c
SRCS+=	dvo_sil164.c
SRCS+=	dvo_tfp410.c
SRCS+=	g4x_dp.c
SRCS+=	g4x_hdmi.c
SRCS+=	hsw_ips.c
SRCS+=	i9xx_display_sr.c
SRCS+=	i9xx_plane.c
SRCS+=	i9xx_wm.c
SRCS+=	icl_dsi.c
SRCS+=	intel_alpm.c
SRCS+=	intel_atomic.c
SRCS+=	intel_audio.c
SRCS+=	intel_backlight.c
SRCS+=	intel_bios.c
SRCS+=	intel_bo.c
SRCS+=	intel_bw.c
SRCS+=	intel_cdclk.c
SRCS+=	intel_cmtg.c
SRCS+=	intel_color.c
SRCS+=	intel_combo_phy.c
SRCS+=	intel_connector.c
SRCS+=	intel_crt.c
SRCS+=	intel_crtc.c
SRCS+=	intel_crtc_state_dump.c
SRCS+=	intel_cursor.c
SRCS+=	intel_cx0_phy.c
SRCS+=	intel_ddi_buf_trans.c
SRCS+=	intel_ddi.c
SRCS+=	intel_display.c
SRCS+=	intel_display_conversion.c
SRCS+=	intel_display_device.c
SRCS+=	intel_display_driver.c
SRCS+=	intel_display_irq.c
SRCS+=	intel_display_params.c
SRCS+=	intel_display_power.c
SRCS+=	intel_display_power_map.c
SRCS+=	intel_display_power_well.c
SRCS+=	intel_display_reset.c
SRCS+=	intel_display_rpm.c
SRCS+=	intel_display_rps.c
SRCS+=	intel_display_snapshot.c
SRCS+=	intel_display_wa.c
SRCS+=	intel_dkl_phy.c
SRCS+=	intel_dmc.c
SRCS+=	intel_dmc_wl.c
SRCS+=	intel_dp_aux_backlight.c
SRCS+=	intel_dp_aux.c
SRCS+=	intel_dp.c
SRCS+=	intel_dp_hdcp.c
SRCS+=	intel_dpio_phy.c
SRCS+=	intel_dp_link_training.c
SRCS+=	intel_dpll.c
SRCS+=	intel_dpll_mgr.c
SRCS+=	intel_dp_mst.c
SRCS+=	intel_dpt.c
SRCS+=	intel_dpt_common.c
SRCS+=	intel_dp_test.c
SRCS+=	intel_drrs.c
SRCS+=	intel_dsb_buffer.c
SRCS+=	intel_dsb.c
SRCS+=	intel_dsi.c
SRCS+=	intel_dsi_dcs_backlight.c
SRCS+=	intel_dvo.c
SRCS+=	intel_encoder.c
SRCS+=	intel_fb_bo.c
SRCS+=	intel_fb.c
SRCS+=	intel_fbc.c
SRCS+=	intel_fb_pin.c
SRCS+=	intel_fdi.c
SRCS+=	intel_fifo_underrun.c
SRCS+=	intel_flipq.c
SRCS+=	intel_frontbuffer.c
SRCS+=	intel_global_state.c
SRCS+=	intel_gmbus.c
SRCS+=	intel_hdcp.c
SRCS+=	intel_hdcp_gsc.c
SRCS+=	intel_hdmi.c
SRCS+=	intel_hotplug.c
SRCS+=	intel_hotplug_irq.c
SRCS+=	intel_hti.c
SRCS+=	intel_link_bw.c
SRCS+=	intel_load_detect.c
SRCS+=	intel_lspcon.c
SRCS+=	intel_lvds.c
SRCS+=	intel_modeset_lock.c
SRCS+=	intel_modeset_setup.c
SRCS+=	intel_modeset_verify.c
SRCS+=	intel_opregion.c
SRCS+=	intel_overlay.c
SRCS+=	intel_panel.c
SRCS+=	intel_panic.c
SRCS+=	intel_pch.c
SRCS+=	intel_pch_display.c
SRCS+=	intel_pch_refclk.c
SRCS+=	intel_pfit.c
SRCS+=	intel_plane.c
SRCS+=	intel_plane_initial.c
SRCS+=	intel_pmdemand.c
SRCS+=	intel_pps.c
SRCS+=	intel_psr.c
SRCS+=	intel_qp_tables.c
SRCS+=	intel_quirks.c
SRCS+=	intel_sbi.c
SRCS+=	intel_sdvo.c
SRCS+=	intel_snps_hdmi_pll.c
SRCS+=	intel_snps_phy.c
SRCS+=	intel_sprite.c
SRCS+=	intel_sprite_uapi.c
SRCS+=	intel_tc.c
SRCS+=	intel_tv.c
SRCS+=	intel_vblank.c
SRCS+=	intel_vdsc.c
SRCS+=	intel_vga.c
SRCS+=	intel_vrr.c
SRCS+=	intel_wm.c
SRCS+=	skl_scaler.c
SRCS+=	skl_universal_plane.c
SRCS+=	skl_watermark.c
SRCS+=	vlv_dsi_pll.c
SRCS+=	vlv_sideband.c
SRCS+=	i915_gem_busy.c
SRCS+=	i915_gem_clflush.c
SRCS+=	i915_gem_context.c
SRCS+=	i915_gem_create.c
SRCS+=	i915_gem_dmabuf.c
SRCS+=	i915_gem_domain.c
SRCS+=	i915_gem_execbuffer.c
SRCS+=	i915_gemfs.c
SRCS+=	i915_gem_internal.c
SRCS+=	i915_gem_lmem.c
SRCS+=	i915_gem_mman.c
SRCS+=	i915_gem_object.c
SRCS+=	i915_gem_pages.c
SRCS+=	i915_gem_phys.c
SRCS+=	i915_gem_pm.c
SRCS+=	i915_gem_region.c
SRCS+=	i915_gem_shmem.c
SRCS+=	i915_gem_shrinker.c
SRCS+=	i915_gem_stolen.c
SRCS+=	i915_gem_throttle.c
SRCS+=	i915_gem_tiling.c
SRCS+=	i915_gem_ttm.c
SRCS+=	i915_gem_ttm_move.c
SRCS+=	i915_gem_ttm_pm.c
SRCS+=	i915_gem_userptr.c
SRCS+=	i915_gem_wait.c
SRCS+=	gen2_engine_cs.c
SRCS+=	gen6_engine_cs.c
SRCS+=	gen6_ppgtt.c
SRCS+=	gen6_renderstate.c
SRCS+=	gen7_renderclear.c
SRCS+=	gen7_renderstate.c
SRCS+=	gen8_engine_cs.c
SRCS+=	gen8_ppgtt.c
SRCS+=	gen8_renderstate.c
SRCS+=	gen9_renderstate.c
SRCS+=	intel_breadcrumbs.c
SRCS+=	intel_context.c
SRCS+=	intel_context_sseu.c
SRCS+=	intel_engine_cs.c
SRCS+=	intel_engine_heartbeat.c
SRCS+=	intel_engine_pm.c
SRCS+=	intel_engine_user.c
SRCS+=	intel_execlists_submission.c
SRCS+=	intel_ggtt.c
SRCS+=	intel_ggtt_fencing.c
SRCS+=	intel_ggtt_gmch.c
SRCS+=	intel_gt_buffer_pool.c
SRCS+=	intel_gt.c
SRCS+=	intel_gt_ccs_mode.c
SRCS+=	intel_gt_clock_utils.c
SRCS+=	intel_gt_irq.c
SRCS+=	intel_gt_mcr.c
SRCS+=	intel_gt_pm.c
SRCS+=	intel_gt_pm_irq.c
SRCS+=	intel_gt_requests.c
SRCS+=	intel_gt_sysfs.c
SRCS+=	intel_gt_sysfs_pm.c
SRCS+=	intel_gtt.c
SRCS+=	intel_llc.c
SRCS+=	intel_lrc.c
SRCS+=	intel_migrate.c
SRCS+=	intel_mocs.c
SRCS+=	intel_ppgtt.c
SRCS+=	intel_rc6.c
SRCS+=	intel_renderstate.c
SRCS+=	intel_reset.c
SRCS+=	intel_ring.c
SRCS+=	intel_ring_submission.c
SRCS+=	intel_rps.c
SRCS+=	intel_sa_media.c
SRCS+=	intel_sseu.c
SRCS+=	intel_timeline.c
SRCS+=	intel_tlb.c
SRCS+=	intel_wopcm.c
SRCS+=	intel_workarounds.c
SRCS+=	shmem_utils.c
SRCS+=	sysfs_engines.c
SRCS+=	intel_gsc_fw.c
SRCS+=	intel_gsc_proxy.c
SRCS+=	intel_gsc_uc.c
SRCS+=	intel_gsc_uc_heci_cmd_submit.c
SRCS+=	intel_guc_ads.c
SRCS+=	intel_guc.c
SRCS+=	intel_guc_capture.c
SRCS+=	intel_guc_ct.c
SRCS+=	intel_guc_fw.c
SRCS+=	intel_guc_hwconfig.c
SRCS+=	intel_guc_log.c
SRCS+=	intel_guc_rc.c
SRCS+=	intel_guc_slpc.c
SRCS+=	intel_guc_submission.c
SRCS+=	intel_huc.c
SRCS+=	intel_huc_fw.c
SRCS+=	intel_uc.c
SRCS+=	intel_uc_fw.c
SRCS+=	i915_active.c
SRCS+=	i915_cmd_parser.c
SRCS+=	i915_config.c
SRCS+=	i915_deps.c
SRCS+=	i915_driver.c
SRCS+=	i915_drm_client.c
SRCS+=	i915_gem.c
SRCS+=	i915_gem_evict.c
SRCS+=	i915_gem_gtt.c
SRCS+=	i915_gem_ww.c
SRCS+=	i915_getparam.c
SRCS+=	i915_ioctl.c
SRCS+=	i915_irq.c
SRCS+=	i915_memcpy.c
SRCS+=	i915_mitigations.c
SRCS+=	i915_module.c
SRCS+=	i915_params.c
SRCS+=	i915_pci.c
SRCS+=	i915_perf.c
SRCS+=	i915_query.c
SRCS+=	i915_request.c
SRCS+=	i915_scatterlist.c
SRCS+=	i915_scheduler.c
SRCS+=	i915_sw_fence.c
SRCS+=	i915_sw_fence_work.c
SRCS+=	i915_switcheroo.c
SRCS+=	i915_syncmap.c
SRCS+=	i915_sysfs.c
SRCS+=	i915_timer_util.c
SRCS+=	i915_ttm_buddy_manager.c
SRCS+=	i915_user_extensions.c
SRCS+=	i915_utils.c
SRCS+=	i915_vgpu.c
SRCS+=	i915_vma.c
SRCS+=	i915_vma_resource.c
SRCS+=	intel_clock_gating.c
SRCS+=	intel_cpu_info.c
SRCS+=	intel_device_info.c
SRCS+=	intel_memory_region.c
SRCS+=	intel_pcode.c
SRCS+=	intel_region_ttm.c
SRCS+=	intel_runtime_pm.c
SRCS+=	intel_step.c
SRCS+=	intel_uncore.c
SRCS+=	intel_wakeref.c
SRCS+=	intel_dram.c
SRCS+=	intel_gmch.c
SRCS+=	intel_rom.c
SRCS+=	vlv_iosf_sb.c
SRCS+=	vlv_suspend.c
SRCS+=	drm618_i915_params_tail.c

# Warning waivers of the Linux files, as for the other 6.18 modules: the sources
# are not edited to please these (void pointer arithmetic, shadowing of a
# global, %lld for a u64, string literals for char *, casts that drop const,
# signed and unsigned compares), and -Winitializer-overrides: the tables of
# intel_display_device.c and i915_pci.c override designated initializers on
# purpose, the driver's own build turns the warning off.
.for f in ${SRCS}
COPTS.${f}+=	-Wno-pointer-arith -Wno-shadow -Wno-format -Wno-write-strings -Wno-cast-qual -Wno-sign-compare -Wno-initializer-overrides
.endfor

# Three files take the address of a member of the packed structures of the
# uapi and of the GuC interface (the driver relies on the layout, the members are
# not used through the pointers unaligned).
.for f in i915_gem_context.c intel_guc_capture.c intel_guc_submission.c
COPTS.${f}+=	-Wno-address-of-packed-member
.endfor

.include <bsd.kmodule.mk>
