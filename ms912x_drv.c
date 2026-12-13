// SPDX-License-Identifier: GPL-2.0-only

#include <linux/module.h>

#include <drm/drm_atomic_helper.h>
#include <drm/drm_cache.h>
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
	const struct ms912x_mode *m = ms912x_get_mode(mode);

	mutex_lock(&ms912x->lock);
	ms912x_power_on(ms912x);
	ms912x->last_valid = false;
	ms912x->n_dirty = 0;
	ms912x->n_prev = 0;

	if (!IS_ERR(m) && (crtc_state->mode_changed || m != ms912x->mode)) {
		ms912x->mode = m;
		ms912x_set_resolution(ms912x, m);
	}
	mutex_unlock(&ms912x->lock);
}

static void ms912x_pipe_disable(struct drm_simple_display_pipe *pipe)
{
	struct ms912x_device *ms912x = to_ms912x(pipe->crtc.dev);

	cancel_work_sync(&ms912x->conv_work);
	flush_workqueue(ms912x->wq);
	mutex_lock(&ms912x->lock);
	ms912x->last_valid = false;
	ms912x->n_dirty = 0;
	ms912x_power_off(ms912x);
	mutex_unlock(&ms912x->lock);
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

static int ms912x_param_wc_read = 1;
module_param_named(wc_read, ms912x_param_wc_read, int, 0644);
MODULE_PARM_DESC(wc_read, "Read the framebuffer with streaming loads (fast on write-combined GPU buffers)");

/*
 * Copy @len bytes at byte @off of row @y of the framebuffer to @dst.
 * The framebuffer usually comes from the GPU (dma-buf) in write-combined
 * memory, where plain loads are 10-30x slower than with drm_memcpy_from_wc.
 */
static void ms912x_read_row_raw(struct drm_framebuffer *fb,
			    const struct iosys_map *map, int y, size_t off,
			    size_t len, void *dst)
{
	struct iosys_map src = *map, d = IOSYS_MAP_INIT_VADDR(dst);

	iosys_map_incr(&src, y * fb->pitches[0] + off);
	if (ms912x_param_wc_read)
		drm_memcpy_from_wc(&d, &src, len);
	else if (src.is_iomem)
		memcpy_fromio(dst, src.vaddr_iomem, len);
	else
		memcpy(dst, src.vaddr, len);
}

static void ms912x_read_row(struct drm_framebuffer *fb,
			    const struct iosys_map *map, int y, size_t off,
			    size_t len, void *dst)
{
	ktime_t t0 = ktime_get();

	ms912x_read_row_raw(fb, map, y, off, len, dst);
	atomic64_add(ktime_to_ns(ktime_sub(ktime_get(), t0)),
		     &to_ms912x(fb->dev)->stats.read_ns);
}

/*
 * Copy the damaged area of the framebuffer into the shadow, comparing row
 * by row, and add what really changed to the dirty list. Rows that change
 * close together form one rect. Called with ms912x->lock held.
 */
static void ms912x_update_shadow(struct ms912x_device *ms912x,
				 struct drm_framebuffer *fb,
				 const struct iosys_map *map,
				 const struct drm_rect *damage)
{
	unsigned int cpp = fb->format->cpp[0];
	unsigned int spitch = fb->width * cpp;
	u8 *shadow = ms912x->last_frame;
	u8 *row = ms912x->row_buf;
	struct drm_rect rect = *damage, band;
	int y, gap = max(ms912x_param_gap, 1);
	bool in_band = false;
	size_t off, len, a, b;

	if (!ms912x->last_valid || ms912x->last_w != fb->width ||
	    ms912x->last_h != fb->height ||
	    ms912x->last_fmt != fb->format->format) {
		ms912x->last_w = fb->width;
		ms912x->last_h = fb->height;
		ms912x->last_fmt = fb->format->format;
		ms912x->last_pitch = spitch;
		ms912x->last_valid = true;
		drm_rect_init(&rect, 0, 0, fb->width, fb->height);
		ms912x_mark_full_dirty(ms912x);
		/* fall through: copy everything */
	}

	rect.x1 = max(rect.x1, 0);
	rect.y1 = max(rect.y1, 0);
	rect.x2 = min_t(int, rect.x2, fb->width);
	rect.y2 = min_t(int, rect.y2, fb->height);
	if (rect.x2 <= rect.x1 || rect.y2 <= rect.y1)
		return;
	/* 16-byte aligned spans let drm_memcpy_from_wc use streaming loads */
	off = ALIGN_DOWN(rect.x1 * cpp, 16);
	len = min_t(size_t, ALIGN(rect.x2 * cpp, 16), spitch) - off;
	rect.x1 = off / cpp;
	rect.x2 = DIV_ROUND_UP(off + len, cpp);

	/* Already waiting to be sent: just refresh the copy, no compare */
	for (y = 0; y < ms912x->n_dirty; y++) {
		const struct drm_rect *d = &ms912x->dirty[y];

		if (d->x1 <= rect.x1 && d->y1 <= rect.y1 &&
		    d->x2 >= rect.x2 && d->y2 >= rect.y2) {
			for (y = rect.y1; y < rect.y2; y++)
				ms912x_read_row(fb, map, y, off, len,
						shadow + y * spitch + off);
			return;
		}
	}

	for (y = rect.y1; y < rect.y2; y++) {
		u8 *d = shadow + y * spitch + off;
		int x1, x2;

		ms912x_read_row(fb, map, y, off, len, row);
		/* Kernel memcmp is a byte loop on x86: compare 8 bytes at a time */
		for (a = 0; a < len; a += 8)
			if (*(u64 *)(row + a) != *(u64 *)(d + a))
				break;
		if (a >= len) {
			if (in_band && y - band.y2 >= gap) {
				ms912x_add_dirty(ms912x, &band);
				in_band = false;
			}
			continue;
		}
		for (b = len; b > a; b -= 8)
			if (*(u64 *)(row + b - 8) != *(u64 *)(d + b - 8))
				break;
		x1 = (off + a) / cpp;
		x2 = DIV_ROUND_UP(off + b, cpp);
		memcpy(d + a, row + a, b - a);
		if (in_band) {
			band.x1 = min(band.x1, x1);
			band.x2 = max(band.x2, x2);
			band.y2 = y + 1;
		} else {
			drm_rect_init(&band, x1, y, x2 - x1, 1);
			in_band = true;
		}
	}
	if (in_band)
		ms912x_add_dirty(ms912x, &band);
}

static void ms912x_pipe_update(struct drm_simple_display_pipe *pipe,
			       struct drm_plane_state *old_state)
{
	struct drm_plane_state *state = pipe->plane.state;
	struct drm_shadow_plane_state *shadow_plane_state =
		to_drm_shadow_plane_state(state);
	struct drm_framebuffer *fb = state->fb;
	struct ms912x_device *ms912x;
	struct drm_rect damage;
	int n_before, idx;
	u64 dirty_before;
	ktime_t t0, t1;

	if (!fb || !drm_atomic_helper_damage_merged(old_state, state, &damage))
		return;
	ms912x = to_ms912x(fb->dev);
	if (!ms912x->last_frame || !ms912x->row_buf ||
	    !drm_dev_enter(fb->dev, &idx))
		return;
	t0 = ktime_get();
	if (drm_gem_fb_begin_cpu_access(fb, DMA_FROM_DEVICE))
		goto exit;
	t1 = ktime_get();
	atomic64_add(ktime_to_ns(ktime_sub(t1, t0)), &ms912x->stats.access_ns);

	t0 = ktime_get();
	mutex_lock(&ms912x->lock);
	atomic64_add(ktime_to_ns(ktime_sub(ktime_get(), t0)), &ms912x->stats.lock_ns);
	n_before = ms912x->n_dirty;
	dirty_before = n_before ? (u64)drm_rect_width(&ms912x->dirty[0]) << 32 |
					  drm_rect_height(&ms912x->dirty[0]) : 0;
	ms912x_update_shadow(ms912x, fb, &shadow_plane_state->data[0], &damage);
	if (ms912x->n_dirty == n_before && (!n_before ||
	    dirty_before == ((u64)drm_rect_width(&ms912x->dirty[0]) << 32 |
			     drm_rect_height(&ms912x->dirty[0]))))
		atomic64_inc(&ms912x->stats.nochange);
	mutex_unlock(&ms912x->lock);
	atomic64_add(ktime_to_ns(ktime_sub(ktime_get(), t0)),
		     &ms912x->stats.diff_ns);
	atomic64_inc(&ms912x->stats.commits);

	t0 = ktime_get();
	drm_gem_fb_end_cpu_access(fb, DMA_FROM_DEVICE);
	atomic64_add(ktime_to_ns(ktime_sub(ktime_get(), t0)), &ms912x->stats.access_ns);
	queue_work(system_highpri_wq, &ms912x->conv_work);
exit:
	drm_dev_exit(idx);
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

	mutex_init(&ms912x->lock);
	INIT_WORK(&ms912x->conv_work, ms912x_conv_work);

	/* This stops weird behavior in the device */
	ms912x_set_resolution(ms912x, &ms912x_mode_list[0]);

	ms912x->wq = alloc_ordered_workqueue("ms912x", WQ_HIGHPRI);
	if (!ms912x->wq) {
		ret = -ENOMEM;
		goto err_put_device;
	}

	/* Shadow copy of the screen: diffing and conversion work from it */
	ms912x->last_frame = vmalloc(MS912X_MAX_FRAME);
	ms912x->row_buf = kmalloc(2048 * 4, GFP_KERNEL);
	if (!ms912x->last_frame || !ms912x->row_buf) {
		ret = -ENOMEM;
		goto err_free_requests;
	}

	for (i = 0; i < MS912X_NUM_BUFS; i++) {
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

	if (ms912x_stats_init(ms912x))
		drm_warn(dev, "no stats file");

	return 0;

err_free_requests:
	for (i = 0; i < MS912X_NUM_BUFS; i++)
		ms912x_free_request(&ms912x->requests[i]);
	destroy_workqueue(ms912x->wq);
	vfree(ms912x->last_frame);
	kfree(ms912x->row_buf);
err_put_device:
	put_device(ms912x->dmadev);
	return ret;
}

static void ms912x_usb_disconnect(struct usb_interface *interface)
{
	struct ms912x_device *ms912x = usb_get_intfdata(interface);
	struct drm_device *dev = &ms912x->drm;

	int i;

	ms912x_stats_fini(ms912x);
	drm_kms_helper_poll_fini(dev);
	drm_dev_unplug(dev);
	/* Disables the pipe: needs the workqueue still alive */
	drm_atomic_helper_shutdown(dev);

	cancel_work_sync(&ms912x->conv_work);
	flush_workqueue(ms912x->wq);
	cancel_work_sync(&ms912x->conv_work);
	for (i = 0; i < MS912X_NUM_BUFS; i++) {
		cancel_work_sync(&ms912x->requests[i].work);
		ms912x_free_request(&ms912x->requests[i]);
	}
	destroy_workqueue(ms912x->wq);
	vfree(ms912x->last_frame);
	ms912x->last_frame = NULL;
	kfree(ms912x->row_buf);
	ms912x->row_buf = NULL;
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
