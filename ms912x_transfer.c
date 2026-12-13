#include <linux/dma-buf.h>
#include <linux/module.h>
#include <linux/vmalloc.h>
#include <linux/timer.h>

#include <asm/fpu/api.h>

#include <drm/drm_drv.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_gem_framebuffer_helper.h>

#include "ms912x.h"

/* Runtime knobs (/sys/module/ms912x/parameters), mostly for measuring. */
int ms912x_param_merge_prev = 1;
module_param_named(merge_prev, ms912x_param_merge_prev, int, 0644);
MODULE_PARM_DESC(merge_prev, "Resend the previous update too: the device double buffers, without it areas flicker");

int ms912x_param_nbufs = 1;
module_param_named(nbufs, ms912x_param_nbufs, int, 0644);
MODULE_PARM_DESC(nbufs, "Transfer buffers in flight (1-4)");

int ms912x_param_gap = 16;
module_param_named(gap, ms912x_param_gap, int, 0644);
MODULE_PARM_DESC(gap, "Merge changed areas closer than this many pixels");

static void ms912x_stat_max(atomic64_t *v, s64 val)
{
	s64 old = atomic64_read(v);

	while (val > old) {
		s64 cur = atomic64_cmpxchg(v, old, val);

		if (cur == old)
			break;
		old = cur;
	}
}

static void ms912x_request_timeout(struct timer_list *t)
{
	struct ms912x_usb_request *request =
		container_of(t, struct ms912x_usb_request, timer);
	usb_sg_cancel(&request->sgr);
}

static void ms912x_request_work(struct work_struct *work)
{
	struct ms912x_usb_request *request =
		container_of(work, struct ms912x_usb_request, work);
	struct ms912x_device *ms912x = request->ms912x;
	struct usb_device *usbdev = interface_to_usbdev(ms912x->intf);
	struct usb_sg_request *sgr = &request->sgr;
	struct sg_table *transfer_sgt = &request->transfer_sgt;
	ktime_t t0, t1;
	s64 dt;

	timer_setup(&request->timer, ms912x_request_timeout, 0);
	t0 = ktime_get();
	if (!usb_sg_init(sgr, usbdev, usb_sndbulkpipe(usbdev, 0x04), 0,
			 transfer_sgt->sgl, transfer_sgt->nents,
			 request->transfer_len, GFP_KERNEL)) {
		mod_timer(&request->timer, jiffies + msecs_to_jiffies(5000));
		usb_sg_wait(sgr);
		timer_shutdown_sync(&request->timer);
		if (sgr->status)
			atomic64_inc(&ms912x->stats.errors);
	} else {
		atomic64_inc(&ms912x->stats.errors);
	}
	t1 = ktime_get();
	dt = ktime_to_ns(ktime_sub(t1, t0));
	atomic64_add(dt, &ms912x->stats.usb_ns);
	ms912x_stat_max(&ms912x->stats.usb_max_ns, dt);
	atomic64_add(ktime_to_ns(ktime_sub(t1, request->queued)),
		     &ms912x->stats.lat_ns);
	atomic64_inc(&ms912x->stats.transfers);
	atomic64_add(request->transfer_len, &ms912x->stats.bytes);

	complete(&request->done);
	/* More may have changed while we were sending */
	queue_work(system_highpri_wq, &ms912x->conv_work);
}

void ms912x_free_request(struct ms912x_usb_request *request)
{
	if (!request->transfer_buffer)
		return;
	sg_free_table(&request->transfer_sgt);
	vfree(request->transfer_buffer);
	request->transfer_buffer = NULL;
	request->alloc_len = 0;
}

int ms912x_init_request(struct ms912x_device *ms912x,
			struct ms912x_usb_request *request, size_t len)
{
	int ret, i;
	unsigned int num_pages;
	void *data;
	struct page **pages;
	void *ptr;

	data = vmalloc_32(len);
	if (!data)
		return -ENOMEM;

	num_pages = DIV_ROUND_UP(len, PAGE_SIZE);
	pages = kmalloc_array(num_pages, sizeof(struct page *), GFP_KERNEL);
	if (!pages) {
		ret = -ENOMEM;
		goto err_vfree;
	}

	for (i = 0, ptr = data; i < num_pages; i++, ptr += PAGE_SIZE)
		pages[i] = vmalloc_to_page(ptr);
	ret = sg_alloc_table_from_pages(&request->transfer_sgt, pages,
					num_pages, 0, len, GFP_KERNEL);
	kfree(pages);
	if (ret)
		goto err_vfree;

	request->alloc_len = len;
	request->transfer_buffer = data;
	request->ms912x = ms912x;

	init_completion(&request->done);
	INIT_WORK(&request->work, ms912x_request_work);
	return 0;
err_vfree:
	vfree(data);
	return ret;
}

static const u8 ms912x_end_of_buffer[8] = { 0xff, 0xc0, 0x00, 0x00,
					    0x00, 0x00, 0x00, 0x00 };

/*
 * Write one block (header + pixels) for @rect, taken from the shadow copy,
 * at @dst. @rect is in framebuffer coordinates and already aligned.
 * Returns bytes written.
 */
static size_t ms912x_put_block(struct ms912x_device *ms912x, u8 *dst,
			       const struct drm_rect *rect)
{
	struct ms912x_frame_update_header *header = (void *)dst;
	const u8 *shadow = ms912x->last_frame;
	unsigned int pitch = ms912x->last_pitch;
	int x = rect->x1, y1 = rect->y1;
	int w = drm_rect_width(rect), h = drm_rect_height(rect);
	bool rgb = ms912x->last_fmt != DRM_FORMAT_UYVY;
	int i;

	header->header = cpu_to_be16(0xff00);
	header->x = x / 16;
	header->y = cpu_to_be16(y1);
	header->width = w / 16;
	header->height = cpu_to_be16(h);
	dst += sizeof(*header);

	for (i = 0; i < h; i++) {
		const u8 *row = shadow + (y1 + i) * pitch;

		if (!rgb) {
			memcpy(dst, row + rect->x1 * 2, w * 2);
		} else {
			const u32 *src = (const u32 *)row + rect->x1;

			/* Keep preemption off only for short stretches */
			if (!(i & 31))
				kernel_fpu_begin();
			ms912x_xrgb_to_yuv422_avx2(dst, src, w);
			if ((i & 31) == 31 || i == h - 1)
				kernel_fpu_end();
		}
		dst += w * 2;
	}
	return sizeof(*header) + (size_t)w * h * 2;
}

static void ms912x_bbox(struct drm_rect *dst, const struct drm_rect *a)
{
	dst->x1 = min(dst->x1, a->x1);
	dst->y1 = min(dst->y1, a->y1);
	dst->x2 = max(dst->x2, a->x2);
	dst->y2 = max(dst->y2, a->y2);
}

/* Merge rects that overlap or are closer than @gap. Returns the new count. */
static int ms912x_coalesce(struct drm_rect *r, int n, int gap)
{
	bool changed = true;
	int i, j;

	while (changed) {
		changed = false;
		for (i = 0; i < n; i++) {
			for (j = i + 1; j < n; j++) {
				if (r[i].x1 > r[j].x2 + gap ||
				    r[j].x1 > r[i].x2 + gap ||
				    r[i].y1 > r[j].y2 + gap ||
				    r[j].y1 > r[i].y2 + gap)
					continue;
				ms912x_bbox(&r[i], &r[j]);
				r[j--] = r[--n];
				changed = true;
			}
		}
	}
	return n;
}

/* Add @rect to the dirty list (at most MS912X_MAX_RECTS). */
void ms912x_add_dirty(struct ms912x_device *ms912x, const struct drm_rect *rect)
{
	struct drm_rect *r = ms912x->dirty;
	int i, n = ms912x->n_dirty;

	if (n < MS912X_MAX_RECTS) {
		r[n++] = *rect;
		ms912x->n_dirty = ms912x_coalesce(r, n, ms912x_param_gap);
		return;
	}
	for (i = 1; i < n; i++)
		ms912x_bbox(&r[0], &r[i]);
	ms912x_bbox(&r[0], rect);
	ms912x->n_dirty = 1;
}

void ms912x_mark_full_dirty(struct ms912x_device *ms912x)
{
	drm_rect_init(&ms912x->dirty[0], 0, 0, ms912x->last_w, ms912x->last_h);
	ms912x->n_dirty = 1;
	ms912x->n_prev = 0;
}

/* The device only takes x and width in multiples of 16. Resolutions like
 * 1366x768 lose the last few columns.
 */
static void ms912x_align_rect(struct ms912x_device *ms912x, struct drm_rect *r)
{
	r->x1 = ALIGN_DOWN(r->x1, 16);
	r->x2 = min(ALIGN(r->x2, 16), ALIGN_DOWN((int)ms912x->last_w, 16));
	r->y2 = min_t(int, r->y2, ms912x->last_h);
}

/*
 * Worker: if a transfer buffer is free and something is dirty, convert the
 * dirty area from the shadow into the buffer and queue it. Runs on every
 * commit and whenever a transfer finishes.
 */
void ms912x_conv_work(struct work_struct *work)
{
	struct ms912x_device *ms912x =
		container_of(work, struct ms912x_device, conv_work);
	struct ms912x_usb_request *req;
	struct drm_rect list[2 * MS912X_MAX_RECTS], bbox;
	int nbufs = clamp(ms912x_param_nbufs, 1, MS912X_NUM_BUFS);
	int n, i;
	size_t len;
	u8 *dst;
	ktime_t t0;

	mutex_lock(&ms912x->lock);
	if (!ms912x->last_valid || !ms912x->mode)
		goto out;

	if (!ms912x->n_dirty)
		goto out;

	if (ms912x->next_request >= nbufs)
		ms912x->next_request = 0;
	req = &ms912x->requests[ms912x->next_request];
	if (!completion_done(&req->done))
		goto out; /* we run again when it finishes */

	n = 0;
	for (i = 0; i < ms912x->n_dirty; i++)
		list[n++] = ms912x->dirty[i];
	if (ms912x_param_merge_prev)
		for (i = 0; i < ms912x->n_prev; i++)
			list[n++] = ms912x->prev[i];
	for (i = 0; i < n; i++)
		ms912x_align_rect(ms912x, &list[i]);
	n = ms912x_coalesce(list, n, ms912x_param_gap);

	/* One block per transfer. Several blocks back to back corrupt the
	 * image, and an end mark after each block makes the device stall.
	 */
	bbox = list[0];
	for (i = 1; i < n; i++)
		ms912x_bbox(&bbox, &list[i]);

	reinit_completion(&req->done);
	t0 = ktime_get();
	dst = req->transfer_buffer;
	len = 0;
	if (drm_rect_width(&bbox) > 0 && drm_rect_height(&bbox) > 0) {
		len += ms912x_put_block(ms912x, dst, &bbox);
		atomic64_inc(&ms912x->stats.blocks);
	}
	memcpy(dst + len, ms912x_end_of_buffer, sizeof(ms912x_end_of_buffer));
	len += sizeof(ms912x_end_of_buffer);
	req->queued = ktime_get();
	atomic64_add(ktime_to_ns(ktime_sub(req->queued, t0)),
		     &ms912x->stats.conv_ns);

	/* What we sent now must go to the other device buffer next time */
	for (i = 0; i < ms912x->n_dirty; i++)
		ms912x->prev[i] = ms912x->dirty[i];
	ms912x->n_prev = ms912x->n_dirty;
	ms912x->n_dirty = 0;

	req->transfer_len = len;
	queue_work(ms912x->wq, &req->work);
	ms912x->next_request = (ms912x->next_request + 1) % nbufs;
out:
	mutex_unlock(&ms912x->lock);
}

/* --- statistics in sysfs: /sys/bus/usb/devices/<intf>/ms912x_stats --- */

static ssize_t ms912x_stats_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct ms912x_device *ms912x = usb_get_intfdata(to_usb_interface(dev));
	struct ms912x_stats *s = &ms912x->stats;

	return sysfs_emit(buf,
			  "commits %lld\nnochange %lld\ntransfers %lld\nblocks %lld\n"
			  "bytes %lld\nerrors %lld\nusb_ns %lld\nlat_ns %lld\n"
			  "conv_ns %lld\ndiff_ns %lld\nusb_max_ns %lld\ntime_ns %lld\n"
			  "access_ns %lld\nlock_ns %lld\nread_ns %lld\n",
			  atomic64_read(&s->commits), atomic64_read(&s->nochange),
			  atomic64_read(&s->transfers), atomic64_read(&s->blocks),
			  atomic64_read(&s->bytes), atomic64_read(&s->errors),
			  atomic64_read(&s->usb_ns), atomic64_read(&s->lat_ns),
			  atomic64_read(&s->conv_ns), atomic64_read(&s->diff_ns),
			  atomic64_read(&s->usb_max_ns), ktime_get_ns(),
			  atomic64_read(&s->access_ns), atomic64_read(&s->lock_ns),
			  atomic64_read(&s->read_ns));
}

static ssize_t ms912x_stats_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct ms912x_device *ms912x = usb_get_intfdata(to_usb_interface(dev));

	atomic64_set(&ms912x->stats.usb_max_ns, 0);
	return count;
}

static DEVICE_ATTR(ms912x_stats, 0644, ms912x_stats_show, ms912x_stats_store);

int ms912x_stats_init(struct ms912x_device *ms912x)
{
	return device_create_file(&ms912x->intf->dev, &dev_attr_ms912x_stats);
}

void ms912x_stats_fini(struct ms912x_device *ms912x)
{
	device_remove_file(&ms912x->intf->dev, &dev_attr_ms912x_stats);
}
