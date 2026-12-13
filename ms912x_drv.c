// SPDX-License-Identifier: GPL-2.0-only

#include <linux/module.h>

#include <drm/drm_atomic_helper.h>
#include <drm/drm_crtc_helper.h>
#include <drm/drm_damage_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_helper.h>
#include <drm/drm_fbdev_ttm.h>
#include <drm/drm_file.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_gem_shmem_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_print.h>
#include <drm/drm_simple_kms_helper.h>

#include "ms912x.h"

#include <linux/version.h>

#include <linux/timer.h>
#include <linux/vmalloc.h>

static int ms912x_usb_suspend(struct usb_interface *interface,
			      pm_message_t message)
{
	struct drm_device *dev = usb_get_intfdata(interface);

	return drm_mode_config_helper_suspend(dev);
}

static int ms912x_usb_resume(struct usb_interface *interface)
{
	struct drm_device *dev = usb_get_intfdata(interface);

	return drm_mode_config_helper_resume(dev);
}

/*
 * FIXME: Dma-buf sharing requires DMA support by the importing device.
 *        This function is a workaround to make USB devices work as well.
 *        See todo.rst for how to fix the issue in the dma-buf framework.
 */
static struct drm_gem_object *
ms912x_driver_gem_prime_import(struct drm_device *dev, struct dma_buf *dma_buf)
{
	struct ms912x_device *ms912x = to_ms912x(dev);

	if (!ms912x->dmadev)
		return ERR_PTR(-ENODEV);

	return drm_gem_prime_import_dev(dev, dma_buf, ms912x->dmadev);
}

DEFINE_DRM_GEM_FOPS(ms912x_driver_fops);

static const struct drm_driver driver = {
	.driver_features = DRIVER_ATOMIC | DRIVER_GEM | DRIVER_MODESET,

	/* GEM hooks */
	.fops = &ms912x_driver_fops,
	DRM_GEM_SHMEM_DRIVER_OPS,
	.gem_prime_import = ms912x_driver_gem_prime_import,

	.name = DRIVER_NAME,
	.desc = DRIVER_DESC,
	.major = DRIVER_MAJOR,
	.minor = DRIVER_MINOR,
	.patchlevel = DRIVER_PATCHLEVEL,
};

static const struct drm_mode_config_funcs ms912x_mode_config_funcs = {
	.fb_create = drm_gem_fb_create_with_dirty,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

static const struct ms912x_mode ms912x_mode_list[] = {
	/* Found in captures of the Windows driver */
	MS912X_MODE( 800,  600, 60, 0x4200, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1024,  768, 60, 0x4700, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1152,  864, 60, 0x4c00, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1280,  720, 60, 0x4f00, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1280,  800, 60, 0x5700, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1280,  960, 60, 0x5b00, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1280, 1024, 60, 0x6000, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1366,  768, 60, 0x6600, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1400, 1050, 60, 0x6700, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1440,  900, 60, 0x6b00, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1680, 1050, 60, 0x7800, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1920, 1080, 60, 0x8100, MS912X_PIXFMT_UYVY),

	/* Dumped from the device */
	MS912X_MODE( 720,  480, 60, 0x0200, MS912X_PIXFMT_UYVY),
	MS912X_MODE( 720,  576, 60, 0x1100, MS912X_PIXFMT_UYVY),
	MS912X_MODE( 640,  480, 60, 0x4000, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1024,  768, 60, 0x4900, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1280,  600, 60, 0x4e00, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1280,  768, 60, 0x5400, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1280, 1024, 60, 0x6100, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1360,  768, 60, 0x6400, MS912X_PIXFMT_UYVY),
	MS912X_MODE(1600, 1200, 60, 0x7300, MS912X_PIXFMT_UYVY),
	/* TODO: more mode numbers? */
};

static const struct ms912x_mode *
ms912x_get_mode(const struct drm_display_mode *mode)
{
	int i;
	int width = mode->hdisplay;
	int height = mode->vdisplay;
	int hz = drm_mode_vrefresh(mode);
	for (i = 0; i < ARRAY_SIZE(ms912x_mode_list); i++) {
		if (ms912x_mode_list[i].width == width &&
		    ms912x_mode_list[i].height == height &&
		    ms912x_mode_list[i].hz == hz) {
			return &ms912x_mode_list[i];
		}
	}
	return ERR_PTR(-EINVAL);
}

static void ms912x_pipe_enable(struct drm_simple_display_pipe *pipe,
			       struct drm_crtc_state *crtc_state,
			       struct drm_plane_state *plane_state)
{
	struct ms912x_device *ms912x = to_ms912x(pipe->crtc.dev);
	struct drm_display_mode *mode = &crtc_state->mode;

	ms912x_power_on(ms912x);
	ms912x->last_valid = false;

	if (crtc_state->mode_changed) {
		ms912x_set_resolution(ms912x, ms912x_get_mode(mode));
	}
}

static void ms912x_pipe_disable(struct drm_simple_display_pipe *pipe)
{
	struct ms912x_device *ms912x = to_ms912x(pipe->crtc.dev);

	ms912x_power_off(ms912x);
}

static enum drm_mode_status
ms912x_pipe_mode_valid(struct drm_simple_display_pipe *pipe,
		       const struct drm_display_mode *mode)
{
	const struct ms912x_mode *ret = ms912x_get_mode(mode);
	if (IS_ERR(ret)) {
		return MODE_BAD;
	}
	return MODE_OK;
}

static int ms912x_pipe_check(struct drm_simple_display_pipe *pipe,
		      struct drm_plane_state *new_plane_state,
		      struct drm_crtc_state *new_crtc_state)
{
	return 0;
}

static void ms912x_merge_rects(struct drm_rect *dest, struct drm_rect *r1,
			       struct drm_rect *r2)
{
	dest->x1 = min(r1->x1, r2->x1);
	dest->y1 = min(r1->y1, r2->y1);
	dest->x2 = max(r1->x2, r2->x2);
	dest->y2 = max(r1->y2, r2->y2);
}

/*
 * Compare the damaged area against the last frame sent and shrink *rect to
 * what really changed. Returns false if nothing changed.
 */
static bool ms912x_diff_rect(struct ms912x_device *ms912x,
			     struct drm_framebuffer *fb,
			     const struct iosys_map *map, struct drm_rect *rect)
{
	unsigned int cpp = fb->format->cpp[0];
	unsigned int spitch = fb->width * cpp;
	const u8 *src = map->vaddr;
	u8 *shadow = ms912x->last_frame;
	int y, x1 = INT_MAX, x2 = -1, y1 = -1, y2 = -1;
	size_t off, len, a, b;
	bool changed = true;

	if (!shadow || map->is_iomem || spitch * fb->height > MS912X_MAX_FRAME)
		return true;
	if (drm_gem_fb_begin_cpu_access(fb, DMA_FROM_DEVICE))
		return true;

	if (!ms912x->last_valid || ms912x->last_w != fb->width ||
	    ms912x->last_h != fb->height ||
	    ms912x->last_fmt != fb->format->format) {
		for (y = 0; y < fb->height; y++)
			memcpy(shadow + y * spitch, src + y * fb->pitches[0],
			       spitch);
		ms912x->last_w = fb->width;
		ms912x->last_h = fb->height;
		ms912x->last_fmt = fb->format->format;
		ms912x->last_valid = true;
		drm_rect_init(rect, 0, 0, fb->width, fb->height);
		goto out;
	}

	rect->x2 = min_t(int, rect->x2, fb->width);
	rect->y2 = min_t(int, rect->y2, fb->height);
	off = rect->x1 * cpp;
	len = drm_rect_width(rect) * cpp;

	for (y = rect->y1; y < rect->y2; y++) {
		const u8 *s = src + y * fb->pitches[0] + off;
		u8 *d = shadow + y * spitch + off;

		if (!memcmp(s, d, len))
			continue;
		for (a = 0; a < len && s[a] == d[a]; a++)
			;
		for (b = len; b > a && s[b - 1] == d[b - 1]; b--)
			;
		x1 = min_t(int, x1, rect->x1 + a / cpp);
		x2 = max_t(int, x2, rect->x1 + DIV_ROUND_UP(b, cpp));
		if (y1 < 0)
			y1 = y;
		y2 = y + 1;
		memcpy(d, s, len);
	}

	if (y1 < 0)
		changed = false;
	else
		drm_rect_init(rect, x1, y1, x2 - x1, y2 - y1);
out:
	drm_gem_fb_end_cpu_access(fb, DMA_FROM_DEVICE);
	return changed;
}

static void ms912x_pipe_update(struct drm_simple_display_pipe *pipe,
			       struct drm_plane_state *old_state)
{
	struct drm_plane_state *state = pipe->plane.state;
	struct drm_shadow_plane_state *shadow_plane_state =
		to_drm_shadow_plane_state(state);
	struct ms912x_device *ms912x;
	struct drm_rect current_rect, rect;

	if (drm_atomic_helper_damage_merged(old_state, state, &current_rect)) {
		/* The device double buffers, so we need to send the update
		 * rects of the last two frames.
		 */
		ms912x = to_ms912x(state->fb->dev);
		if (!ms912x_diff_rect(ms912x, state->fb,
				      &shadow_plane_state->data[0],
				      &current_rect))
			return; /* nothing really changed */
		ms912x_merge_rects(&rect, &current_rect, &ms912x->update_rect);
		if (ms912x_fb_send_rect(state->fb, &shadow_plane_state->data[0],
					&rect)) {
			/* In case of error, merge the rects to update later */
			ms912x_merge_rects(&ms912x->update_rect,
					   &ms912x->update_rect, &rect);
		} else {
			ms912x->update_rect = current_rect;
		}
	}
}

static const struct drm_simple_display_pipe_funcs ms912x_pipe_funcs = {
	.enable = ms912x_pipe_enable,
	.disable = ms912x_pipe_disable,
	.check = ms912x_pipe_check,
	.mode_valid = ms912x_pipe_mode_valid,
	.update = ms912x_pipe_update,
	DRM_GEM_SIMPLE_DISPLAY_PIPE_SHADOW_PLANE_FUNCS,
};

static const uint32_t ms912x_pipe_formats[] = {
	DRM_FORMAT_UYVY,
	DRM_FORMAT_XRGB8888,
};

static int ms912x_usb_probe(struct usb_interface *interface,
			    const struct usb_device_id *id)
{
	int ret, i;
	struct ms912x_device *ms912x;
	struct drm_device *dev;

	ms912x = devm_drm_dev_alloc(&interface->dev, &driver,
				    struct ms912x_device, drm);
	if (IS_ERR(ms912x))
		return PTR_ERR(ms912x);

	ms912x->intf = interface;
	dev = &ms912x->drm;

	ms912x->dmadev = usb_intf_get_dma_device(interface);
	if (!ms912x->dmadev)
		drm_warn(dev,
			 "buffer sharing not supported"); /* not an error */

	ret = drmm_mode_config_init(dev);
	if (ret)
		goto err_put_device;

	dev->mode_config.min_width = 0;
	dev->mode_config.max_width = 2048;
	dev->mode_config.min_height = 0;
	dev->mode_config.max_height = 2048;
	dev->mode_config.funcs = &ms912x_mode_config_funcs;

	/* This stops weird behavior in the device */
	ms912x_set_resolution(ms912x, &ms912x_mode_list[0]);

	ms912x->wq = alloc_ordered_workqueue("ms912x", WQ_HIGHPRI);
	if (!ms912x->wq) {
		ret = -ENOMEM;
		goto err_put_device;
	}

	/* Optional: without it we just send the damage the compositor reports */
	ms912x->last_frame = vmalloc(MS912X_MAX_FRAME);
	if (!ms912x->last_frame)
		drm_warn(dev, "no memory for frame diffing");

	for (i = 0; i < 4; i++) {
		ret = ms912x_init_request(ms912x, &ms912x->requests[i],
					  2048 * 2048 * 2);
		if (ret)
			goto err_free_requests;
		
		/* All buffers start free so the producer can use them.
		 * (Leaving request 0 not-done blocked every frame forever.)
		 */
		complete(&ms912x->requests[i].done);
	}

	ret = ms912x_connector_init(ms912x);
	if (ret)
		goto err_free_requests;

	ret = drm_simple_display_pipe_init(&ms912x->drm, &ms912x->display_pipe,
					   &ms912x_pipe_funcs,
					   ms912x_pipe_formats,
					   ARRAY_SIZE(ms912x_pipe_formats),
					   NULL, &ms912x->connector);
	if (ret)
		goto err_free_requests;

	drm_plane_enable_fb_damage_clips(&ms912x->display_pipe.plane);

	drm_mode_config_reset(dev);

	usb_set_intfdata(interface, ms912x);

	drm_kms_helper_poll_init(dev);

	ret = drm_dev_register(dev, 0);
	if (ret)
		goto err_free_requests;

	return 0;

err_free_requests:
	for (i = 0; i < 4; i++)
		ms912x_free_request(&ms912x->requests[i]);
	destroy_workqueue(ms912x->wq);
	vfree(ms912x->last_frame);
err_put_device:
	put_device(ms912x->dmadev);
	return ret;
}

static void ms912x_usb_disconnect(struct usb_interface *interface)
{
	struct ms912x_device *ms912x = usb_get_intfdata(interface);
	struct drm_device *dev = &ms912x->drm;

	int i;

	for (i = 0; i < 4; i++) {
		cancel_work_sync(&ms912x->requests[i].work);
		ms912x_free_request(&ms912x->requests[i]);
	}
	destroy_workqueue(ms912x->wq);
	drm_kms_helper_poll_fini(dev);
	drm_dev_unplug(dev);
	drm_atomic_helper_shutdown(dev);
	vfree(ms912x->last_frame);
	ms912x->last_frame = NULL;
	put_device(ms912x->dmadev);
	ms912x->dmadev = NULL;
}

static const struct usb_device_id id_table[] = {
	/* USB 2 */
	{ USB_DEVICE_AND_INTERFACE_INFO(0x534d, 0x6021, 0xff, 0x00, 0x00) },
	/* USB 2 Sometimes this PID will pop up*/
	{ USB_DEVICE_AND_INTERFACE_INFO(0x534d, 0x0821, 0xff, 0x00, 0x00) },
	/* USB 3 */
	{ USB_DEVICE_AND_INTERFACE_INFO(0x345f, 0x9132, 0xff, 0x00, 0x00) },
	{},
};
MODULE_DEVICE_TABLE(usb, id_table);

static struct usb_driver ms912x_driver = {
	.name = "ms912x",
	.probe = ms912x_usb_probe,
	.disconnect = ms912x_usb_disconnect,
	.suspend = ms912x_usb_suspend,
	.resume = ms912x_usb_resume,
	.id_table = id_table,
};
module_usb_driver(ms912x_driver);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Various");
MODULE_DESCRIPTION(DRIVER_DESC);
MODULE_VERSION("0.5.0");
