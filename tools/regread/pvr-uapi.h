/* SPDX-License-Identifier: MIT */
/*
 * The parts of the powervr DRM UAPI (include/uapi/drm/pvr_drm.h, drm.h)
 * that pvr-test uses, for a freestanding build without kernel headers.
 * Layouts and ioctl numbers were checked against the pinned kernel's
 * installed UAPI headers (sizeof, offsetof and the DRM_IOCTL_* values).
 */
#ifndef XDROID_PVR_UAPI_H
#define XDROID_PVR_UAPI_H

typedef unsigned long long x_u64;
typedef unsigned int x_u32;

/* asm-generic/ioctl.h: dir << 30 | size << 16 | type << 8 | nr */
#define X_IOC(dir, nr, size)	((unsigned long)(dir) << 30 | (unsigned long)(size) << 16 | \
				 (unsigned long)'d' << 8 | (nr))
#define X_IOW(nr, type)		X_IOC(1, nr, sizeof(type))
#define X_IOWR(nr, type)	X_IOC(3, nr, sizeof(type))
#define X_DRM_COMMAND_BASE	0x40

struct x_pvr_obj_array {
	x_u32 stride;
	x_u32 count;
	x_u64 array;
};

struct x_pvr_dev_query_gpu_info {
	x_u64 gpu_id;
	x_u32 num_phantoms;
	x_u32 _padding_c;
};

struct x_pvr_heap {
	x_u64 base;
	x_u64 size;
	x_u32 flags;
	x_u32 page_size_log2;
};

struct x_pvr_dev_query_heap_info {
	struct x_pvr_obj_array heaps;
};

struct x_pvr_dev_query_static_data_areas {
	struct x_pvr_obj_array static_data_areas;
};

#define X_PVR_DEV_QUERY_GPU_INFO_GET		0
#define X_PVR_DEV_QUERY_HEAP_INFO_GET		4
#define X_PVR_DEV_QUERY_STATIC_DATA_AREAS_GET	5

struct x_pvr_dev_query_args {
	x_u32 type;
	x_u32 size;
	x_u64 pointer;
};

#define X_PVR_BO_ALLOW_CPU_USERSPACE_ACCESS	(1ULL << 2)

struct x_pvr_create_bo_args {
	x_u64 size;
	x_u32 handle;
	x_u32 _padding_c;
	x_u64 flags;
};

struct x_pvr_get_bo_mmap_offset_args {
	x_u32 handle;
	x_u32 _padding_4;
	x_u64 offset;
};

struct x_pvr_vm_context_args {		/* create and destroy */
	x_u32 handle;
	x_u32 _padding_4;
};

struct x_pvr_vm_map_args {
	x_u32 vm_context_handle;
	x_u32 flags;
	x_u64 device_addr;
	x_u32 handle;
	x_u32 _padding_14;
	x_u64 offset;
	x_u64 size;
};

struct x_pvr_vm_unmap_args {
	x_u32 vm_context_handle;
	x_u32 _padding_4;
	x_u64 device_addr;
	x_u64 size;
};

struct x_pvr_create_context_args {
	x_u32 type;
	x_u32 flags;
	int priority;
	x_u32 handle;
	x_u64 static_context_state;
	x_u32 static_context_state_len;
	x_u32 vm_context_handle;
	x_u64 callstack_addr;
};

struct x_pvr_job {
	x_u32 type;			/* 0: geometry */
	x_u32 context_handle;
	x_u32 flags;
	x_u32 cmd_stream_len;
	x_u64 cmd_stream;
	struct x_pvr_obj_array sync_ops;
	x_u32 hwrt_set_handle;
	x_u32 hwrt_data_index;
};

struct x_pvr_submit_jobs_args {
	struct x_pvr_obj_array jobs;
};

/*
 * x-droid's Apple render job (version 1), the command stream of a geometry
 * job: drivers/gpu/drm/imagination/pvr_apple.h, struct pvr_apple_render.
 */
#define X_PVR_APPLE_RENDER_MAGIC	0x31524458	/* "XDR1" */

struct x_pvr_apple_render {
	x_u32 magic;
	x_u32 vm_context_handle;
	x_u64 stream_va;
	x_u64 target_va;
	x_u32 width, height;
	x_u32 stride_px;
	x_u32 format;			/* 0: x2r10g10b10, 1: xrgb8888 */
	x_u32 clear_rgba[4];		/* IEEE single bits */
	x_u32 flags;			/* X_PVR_APPLE_RENDER_* */
	x_u32 _reserved;
	x_u64 depth_va;			/* 0036: with the depth flags (an 80-byte command) */
	x_u32 depth_clear;
	x_u32 stencil_clear;		/* 0037 */
	x_u64 scissor_va;		/* 0041: with the flags below (a 96-byte command) */
	x_u64 dbias_va;
};

#define X_PVR_APPLE_RENDER_DEPTH_LOAD	(1 << 1)
#define X_PVR_APPLE_RENDER_DEPTH_STORE	(1 << 2)
#define X_PVR_APPLE_RENDER_STENCIL_LOAD	(1 << 3)
#define X_PVR_APPLE_RENDER_STENCIL_STORE	(1 << 4)
#define X_PVR_APPLE_RENDER_DEPTH_16	(1 << 5)	/* 0038: 16-bit unorm depth */
#define X_PVR_APPLE_RENDER_TWIDDLED	(1 << 6)	/* 0039: a twiddled texture level */
#define X_PVR_APPLE_RENDER_SCISSOR	(1 << 7)	/* 0041: scissor_va, the scissor table */
#define X_PVR_APPLE_RENDER_DEPTH_BIAS	(1 << 8)	/* 0041: dbias_va, the depth-bias table */
#define X_PVR_APPLE_RENDER_TABLE_SIZE	8192
/* formats: 0 x2r10g10b10, 1 xrgb8888, 2 rgba8 (0039), 3 b5g6r5, 4 a4b4g4r4,
 * 5 a1b5g5r5, 6 b5g5r5a1 (0040: 2 bytes per pixel) */

/* tiles start as the target's pixels instead of the clear (xrgb8888; 0035) */
#define X_PVR_APPLE_RENDER_LOAD	(1 << 0)

/*
 * x-droid's Apple compute job (version 1), the command stream of a compute
 * job: drivers/gpu/drm/imagination/pvr_apple.h, struct pvr_apple_compute.
 */
#define X_PVR_APPLE_COMPUTE_MAGIC	0x31434458	/* "XDC1" */
#define X_PVR_JOB_TYPE_COMPUTE		2
#define X_PVR_CTX_TYPE_COMPUTE		1

struct x_pvr_apple_compute {
	x_u32 magic;
	x_u32 vm_context_handle;	/* 0 with a context */
	x_u64 stream_va;		/* the CDM control stream */
	x_u32 flags;			/* 0 */
	x_u32 _reserved0;
	x_u64 _reserved1;
};

struct x_pvr_destroy_context_args {
	x_u32 handle;
	x_u32 _padding_4;
};

/* a job's sync operation: wait for, or signal, a syncobj (binary or timeline) */
#define X_PVR_SYNC_OP_FLAG_HANDLE_TYPE_SYNCOBJ		0
#define X_PVR_SYNC_OP_FLAG_HANDLE_TYPE_TIMELINE_SYNCOBJ	1
#define X_PVR_SYNC_OP_FLAG_SIGNAL			(1u << 31)
#define X_PVR_SYNC_OP_FLAG_WAIT				0

struct x_pvr_sync_op {
	x_u32 handle;
	x_u32 flags;
	x_u64 value;
};

struct x_syncobj_create {
	x_u32 handle;
	x_u32 flags;
};

struct x_syncobj_destroy {
	x_u32 handle;
	x_u32 pad;
};

struct x_syncobj_wait {
	x_u64 handles;
	long long timeout_nsec;		/* absolute, CLOCK_MONOTONIC */
	x_u32 count_handles;
	x_u32 flags;
	x_u32 first_signaled;
	x_u32 pad;
	x_u64 deadline_nsec;
};

struct x_gem_close {
	x_u32 handle;
	x_u32 pad;
};

#define X_IOCTL_PVR_DEV_QUERY		X_IOWR(X_DRM_COMMAND_BASE + 0x00, struct x_pvr_dev_query_args)
#define X_IOCTL_PVR_CREATE_BO		X_IOWR(X_DRM_COMMAND_BASE + 0x01, struct x_pvr_create_bo_args)
#define X_IOCTL_PVR_GET_BO_MMAP_OFFSET	X_IOWR(X_DRM_COMMAND_BASE + 0x02, struct x_pvr_get_bo_mmap_offset_args)
#define X_IOCTL_PVR_CREATE_VM_CONTEXT	X_IOWR(X_DRM_COMMAND_BASE + 0x03, struct x_pvr_vm_context_args)
#define X_IOCTL_PVR_DESTROY_VM_CONTEXT	X_IOW(X_DRM_COMMAND_BASE + 0x04, struct x_pvr_vm_context_args)
#define X_IOCTL_PVR_VM_MAP		X_IOW(X_DRM_COMMAND_BASE + 0x05, struct x_pvr_vm_map_args)
#define X_IOCTL_PVR_VM_UNMAP		X_IOW(X_DRM_COMMAND_BASE + 0x06, struct x_pvr_vm_unmap_args)
#define X_IOCTL_PVR_CREATE_CONTEXT	X_IOWR(X_DRM_COMMAND_BASE + 0x07, struct x_pvr_create_context_args)
#define X_IOCTL_PVR_SUBMIT_JOBS		X_IOW(X_DRM_COMMAND_BASE + 0x0d, struct x_pvr_submit_jobs_args)
#define X_IOCTL_PVR_DESTROY_CONTEXT	X_IOW(X_DRM_COMMAND_BASE + 0x08, struct x_pvr_destroy_context_args)
#define X_IOCTL_GEM_CLOSE		X_IOW(0x09, struct x_gem_close)
#define X_IOCTL_SYNCOBJ_CREATE		X_IOWR(0xBF, struct x_syncobj_create)
#define X_IOCTL_SYNCOBJ_DESTROY		X_IOWR(0xC0, struct x_syncobj_destroy)
#define X_IOCTL_SYNCOBJ_WAIT		X_IOWR(0xC3, struct x_syncobj_wait)

#endif
