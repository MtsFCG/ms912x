
#ifndef MS912X_H
#define MS912X_H

#include <linux/mm_types.h>
#include <linux/scatterlist.h>
#include <linux/usb.h>

#include <drm/drm_device.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem.h>
#include <drm/drm_simple_kms_helper.h>

#define DRIVER_NAME "ms912x"
#define DRIVER_DESC "MacroSilicon USB to VGA/HDMI"
#define DRIVER_DATE "20220101"

#define DRIVER_MAJOR 0
#define DRIVER_MINOR 5
#define DRIVER_PATCHLEVEL 0

#define MS912X_NUM_BUFS 4
#define MS912X_MAX_RECTS 16

struct ms912x_usb_request {
	void *transfer_buffer;
	struct ms912x_device *ms912x;
	size_t transfer_len;
	size_t alloc_len;
	struct sg_table transfer_sgt;
	struct usb_sg_request sgr;
	struct work_struct work;
	struct timer_list timer;
	struct completion done;
	ktime_t queued;
};

#define MS912X_MAX_FRAME (2048 * 2048 * 4)

struct ms912x_stats {
	atomic64_t commits;	/* plane updates with damage */
	atomic64_t nochange;	/* commits whose damage did not change pixels */
	atomic64_t transfers;	/* bulk transfers sent */
	atomic64_t blocks;	/* rect blocks sent (several per transfer) */
	atomic64_t bytes;
	atomic64_t errors;
	atomic64_t usb_ns;	/* time inside usb_sg_wait */
	atomic64_t lat_ns;	/* converted -> transfer done */
	atomic64_t conv_ns;	/* shadow -> UYVY conversion */
	atomic64_t diff_ns;	/* fb -> shadow compare + copy */
	atomic64_t access_ns;	/* begin/end_cpu_access */
	atomic64_t lock_ns;	/* waiting for the shadow lock */
	atomic64_t read_ns;	/* reading framebuffer rows */
	atomic64_t usb_max_ns;
};

struct ms912x_device {
	struct drm_device drm;
	struct usb_interface *intf;
	struct device *dmadev;

	struct drm_connector connector;
	struct drm_simple_display_pipe display_pipe;

	/* Transfer buffers. A worker converts the dirty area from the shadow
	 * copy into a free buffer and queues it on @wq; commits never wait
	 * for USB.
	 */
	int next_request;
	struct ms912x_usb_request requests[MS912X_NUM_BUFS];

	/* Ordered queue: transfers go out one at a time, in order.
	 * Parallel usb_sg requests on the same bulk endpoint interleave
	 * their URBs and corrupt the image.
	 */
	struct workqueue_struct *wq;
	struct work_struct conv_work;

	/* Copy of the framebuffer (format of the last fb). Compared against
	 * new frames to find what really changed (KWin on a secondary GPU
	 * always reports full-screen damage) and converted from by the worker.
	 * @lock protects the shadow, the rect lists and the mode.
	 */
	struct mutex lock;
	u8 *last_frame;
	u8 *row_buf;		/* one framebuffer row, cached memory */
	bool last_valid;
	u32 last_w, last_h, last_fmt, last_pitch;
	struct drm_rect dirty[MS912X_MAX_RECTS];
	int n_dirty;
	/* Rects sent in the previous transfer (device double buffers) */
	struct drm_rect prev[MS912X_MAX_RECTS];
	int n_prev;

	const struct ms912x_mode *mode;

	struct ms912x_stats stats;
};
struct ms912x_request {
	u8 type;
	__be16 addr;
	u8 data[5];
} __attribute__((packed));

struct ms912x_write_request {
	u8 type;
	u8 addr;
	u8 data[6];
} __attribute__((packed));

struct ms912x_resolution_request {
	__be16 width;
	__be16 height;
	__be16 pixel_format;
} __attribute__((packed));

struct ms912x_mode_request {
	__be16 mode;
	__be16 width;
	__be16 height;
} __attribute__((packed));

struct ms912x_frame_update_header {
	__be16 header; /* ff 00 */
	u8 x; /* left in multiple of 16 */
	__be16 y;
	u8 width; /* width in multiples of 16 */
	__be16 height;
} __attribute__((packed));

struct ms912x_mode {
	int width;
	int height;
	int hz;
	int mode;
	int pix_fmt;
};

#define MS912X_PIXFMT_UYVY 0x2200
#define MS912X_PIXFMT_RGB 0x1100

#define MS912X_MODE(w, h, z, m, f)                                             \
	{                                                                      \
		.width = w, .height = h, .hz = z, .mode = m, .pix_fmt = f      \
	}

#define MS912X_MAX_TRANSFER_LENGTH 65536

#define to_ms912x(x) container_of(x, struct ms912x_device, drm)

int ms912x_read_byte(struct ms912x_device *ms912x, u16 address);
int ms912x_connector_init(struct ms912x_device *ms912x);
int ms912x_set_resolution(struct ms912x_device *ms912x,
			  const struct ms912x_mode *mode);

int ms912x_power_on(struct ms912x_device *ms912x);
int ms912x_power_off(struct ms912x_device *ms912x);

void ms912x_conv_work(struct work_struct *work);
void ms912x_mark_full_dirty(struct ms912x_device *ms912x);
void ms912x_add_dirty(struct ms912x_device *ms912x, const struct drm_rect *rect);
int ms912x_stats_init(struct ms912x_device *ms912x);
void ms912x_stats_fini(struct ms912x_device *ms912x);

extern int ms912x_param_merge_prev;
extern int ms912x_param_nbufs;
extern int ms912x_param_gap;

void ms912x_free_request(struct ms912x_usb_request *request);
int ms912x_init_request(struct ms912x_device *ms912x,
			struct ms912x_usb_request *request, size_t len);

void ms912x_xrgb_to_yuv422_avx2(u8 *dst, const u32 *src, int width);
#endif