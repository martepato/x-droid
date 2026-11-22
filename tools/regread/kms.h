/* SPDX-License-Identifier: MIT */
/*
 * kms.h: the minimum of DRM/KMS for x-droid's freestanding tools (legacy
 * modesetting on one CRTC: dumb buffers, SETCRTC, page flips with events).
 * Layouts from include/uapi/drm/drm.h and drm_mode.h (aarch64). Needs
 * sys.h first and a "static long kms_ioctl(int fd, unsigned long req, void
 * *arg)" provided by the includer.
 */
#ifndef XDROID_KMS_H
#define XDROID_KMS_H

#ifndef SYS_read
#define SYS_read	63
#endif

#define KMS_IOWR(nr, size)	(0xc0000000ul | ((unsigned long)(size) << 16) | (0x64 << 8) | (nr))

struct kms_card_res {
	u64 fb_id_ptr, crtc_id_ptr, connector_id_ptr, encoder_id_ptr;
	u32 count_fbs, count_crtcs, count_connectors, count_encoders;
	u32 min_width, max_width, min_height, max_height;
};

struct kms_modeinfo {
	u32 clock;
	unsigned short hdisplay, hsync_start, hsync_end, htotal, hskew;
	unsigned short vdisplay, vsync_start, vsync_end, vtotal, vscan;
	u32 vrefresh, flags, type;
	char name[32];
};

struct kms_get_connector {
	u64 encoders_ptr, modes_ptr, props_ptr, prop_values_ptr;
	u32 count_modes, count_props, count_encoders;
	u32 encoder_id, connector_id, connector_type, connector_type_id;
	u32 connection, mm_width, mm_height, subpixel, pad;
};

struct kms_crtc {
	u64 set_connectors_ptr;
	u32 count_connectors, crtc_id, fb_id, x, y, gamma_size, mode_valid;
	struct kms_modeinfo mode;
};

struct kms_create_dumb { u32 height, width, bpp, flags, handle, pitch; u64 size; };
struct kms_map_dumb { u32 handle, pad; u64 offset; };
struct kms_fb_cmd { u32 fb_id, width, height, pitch, bpp, depth, handle; };
struct kms_fb_cmd2 {
	u32 fb_id, width, height, pixel_format, flags;
	u32 handles[4], pitches[4], offsets[4];
	u32 _pad;
	u64 modifier[4];
};
struct kms_page_flip { u32 crtc_id, fb_id, flags, reserved; u64 user_data; };
struct kms_prime_handle { u32 handle, flags; int fd; };

struct kms_event_vblank {
	u32 type, length;
	u64 user_data;
	u32 tv_sec, tv_usec, sequence, crtc_id;
};

#define KMS_IOCTL_GETRESOURCES	KMS_IOWR(0xa0, sizeof(struct kms_card_res))
#define KMS_IOCTL_SETCRTC	KMS_IOWR(0xa2, sizeof(struct kms_crtc))
#define KMS_IOCTL_GETCONNECTOR	KMS_IOWR(0xa7, sizeof(struct kms_get_connector))
#define KMS_IOCTL_ADDFB		KMS_IOWR(0xae, sizeof(struct kms_fb_cmd))
#define KMS_IOCTL_PAGE_FLIP	KMS_IOWR(0xb0, sizeof(struct kms_page_flip))
#define KMS_IOCTL_CREATE_DUMB	KMS_IOWR(0xb2, sizeof(struct kms_create_dumb))
#define KMS_IOCTL_MAP_DUMB	KMS_IOWR(0xb3, sizeof(struct kms_map_dumb))
#define KMS_IOCTL_ADDFB2	KMS_IOWR(0xb8, sizeof(struct kms_fb_cmd2))

#define KMS_FMT_XRGB8888	0x34325258	/* 'XR24' */
#define KMS_FMT_XRGB2101010	0x30335258	/* 'XR30' */
#define KMS_IOCTL_PRIME_HANDLE_TO_FD	KMS_IOWR(0x2d, sizeof(struct kms_prime_handle))
#define KMS_IOCTL_PRIME_FD_TO_HANDLE	KMS_IOWR(0x2e, sizeof(struct kms_prime_handle))

#define KMS_PAGE_FLIP_EVENT	1
#define KMS_EVENT_FLIP_COMPLETE	2
#define KMS_CONNECTED		1

struct kms {
	int fd;
	u32 crtc, connector, width, height;
	struct kms_modeinfo mode;
};

struct kms_buf {
	u32 handle, pitch, fb;
	u64 size;
	volatile u32 *map;
};

/* The first CRTC and the first connected connector with its first mode. */
static long kms_open(struct kms *k, const char *path)
{
	struct kms_card_res res = { 0 };
	struct kms_get_connector conn = { 0 };
	u32 crtcs[4], conns[4];
	struct kms_modeinfo modes[4];
	long err;

	k->fd = sys6(SYS_openat, AT_FDCWD, (long)path, O_RDWR, 0, 0, 0);
	if (k->fd < 0)
		return k->fd;
	err = kms_ioctl(k->fd, KMS_IOCTL_GETRESOURCES, &res);
	if (err)
		return err;
	if (!res.count_crtcs || !res.count_connectors || res.count_crtcs > 4 ||
	    res.count_connectors > 4)
		return -19;
	res.count_fbs = res.count_encoders = 0;
	res.crtc_id_ptr = (u64)crtcs;
	res.connector_id_ptr = (u64)conns;
	err = kms_ioctl(k->fd, KMS_IOCTL_GETRESOURCES, &res);
	if (err)
		return err;
	k->crtc = crtcs[0];
	conn.connector_id = conns[0];
	err = kms_ioctl(k->fd, KMS_IOCTL_GETCONNECTOR, &conn);
	if (err)
		return err;
	if (conn.connection != KMS_CONNECTED || !conn.count_modes)
		return -19;
	if (conn.count_modes > 4)
		conn.count_modes = 4;
	conn.count_props = conn.count_encoders = 0;
	conn.modes_ptr = (u64)modes;
	err = kms_ioctl(k->fd, KMS_IOCTL_GETCONNECTOR, &conn);
	if (err)
		return err;
	k->connector = conns[0];
	k->mode = modes[0];
	k->width = modes[0].hdisplay;
	k->height = modes[0].vdisplay;
	return 0;
}

/* A dumb buffer of the mode's size, mapped, with a framebuffer of format fourcc. */
static long kms_new_buf_fmt(struct kms *k, struct kms_buf *b, u32 fourcc)
{
	struct kms_create_dumb c = { k->height, k->width, 32, 0, 0, 0, 0 };
	struct kms_map_dumb m = { 0 };
	struct kms_fb_cmd2 f = { 0 };
	long err, map;

	err = kms_ioctl(k->fd, KMS_IOCTL_CREATE_DUMB, &c);
	if (err)
		return err;
	m.handle = c.handle;
	err = kms_ioctl(k->fd, KMS_IOCTL_MAP_DUMB, &m);
	if (err)
		return err;
	map = sys6(SYS_mmap, 0, (long)c.size, PROT_READ | PROT_WRITE, MAP_SHARED, k->fd,
		   (long)m.offset);
	if (map < 0 && map > -4096)
		return map;
	f.width = k->width;
	f.height = k->height;
	f.pixel_format = fourcc;
	f.handles[0] = c.handle;
	f.pitches[0] = c.pitch;
	err = kms_ioctl(k->fd, KMS_IOCTL_ADDFB2, &f);
	if (err)
		return err;
	b->handle = c.handle;
	b->pitch = c.pitch;
	b->size = c.size;
	b->fb = f.fb_id;
	b->map = (volatile u32 *)map;
	return 0;
}

/* An XRGB8888 dumb buffer of the mode's size, mapped, with a framebuffer. */
static inline long kms_new_buf(struct kms *k, struct kms_buf *b)
{
	return kms_new_buf_fmt(k, b, KMS_FMT_XRGB8888);
}

static long kms_set(struct kms *k, struct kms_buf *b)
{
	struct kms_crtc c = { 0 };

	c.set_connectors_ptr = (u64)&k->connector;
	c.count_connectors = 1;
	c.crtc_id = k->crtc;
	c.fb_id = b->fb;
	c.mode_valid = 1;
	c.mode = k->mode;
	return kms_ioctl(k->fd, KMS_IOCTL_SETCRTC, &c);
}

static long kms_flip(struct kms *k, struct kms_buf *b, u64 user_data)
{
	struct kms_page_flip f = { k->crtc, b->fb, KMS_PAGE_FLIP_EVENT, 0, user_data };

	return kms_ioctl(k->fd, KMS_IOCTL_PAGE_FLIP, &f);
}

/* Block until a flip completes; returns its event, or a negative error. */
static long kms_wait_flip(struct kms *k, struct kms_event_vblank *ev)
{
	for (;;) {
		long n = sys6(SYS_read, k->fd, (long)ev, sizeof(*ev), 0, 0, 0);

		if (n < 0)
			return n;
		if (n >= (long)sizeof(*ev) && ev->type == KMS_EVENT_FLIP_COMPLETE)
			return 0;
	}
}

#endif
