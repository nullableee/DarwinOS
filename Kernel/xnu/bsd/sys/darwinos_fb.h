#ifndef _SYS_DARWINOS_FB_H_
#define _SYS_DARWINOS_FB_H_

#include <sys/types.h>

/* Syscall 535 selectors. A zero stride also makes older kernels reject this call. */
#define DARWINOS_FB_VIRTIO_PRESENT 6
#define DARWINOS_FB_VIRGL_PRESENT 7
#define DARWINOS_FB_VIRGL_WINDOW_PRESENT 8
#define DARWINOS_FB_CURSOR_EDGE 48
#define DARWINOS_FB_WINDOW_MAX_W 1024
#define DARWINOS_FB_WINDOW_MAX_H 768

struct darwinos_fb_region {
	uint64_t framebuffer;
	uint32_t surface_width, surface_height;
	uint32_t x, y, width, height;
};

/* Cursor pixels are straight BGRA. Underlay rows use DARWINOS_FB_CURSOR_EDGE pixels. */
struct darwinos_fb_layers {
	struct darwinos_fb_region frame;
	uint64_t cursor, underlay;
	int32_t cursor_x, cursor_y;
	uint32_t cursor_width, cursor_height;
};

/*
 * Selector 8 extends selector 7 with one optional Terminal layer below the
 * cursor. cursor_frame still describes the fully software-composited frame
 * and can be passed by itself to selector 7. A zero window means no layer.
 *
 * window and window_underlay are userspace addresses. window holds straight
 * BGRA pixels; window_underlay holds the framebuffer pixels behind the layer.
 * Both arrays use layer-local coordinates, four bytes per pixel, with strides
 * in bytes. Screen clipping does not rebase either array: layer pixel (0, 0)
 * always corresponds to signed screen position (window_x, window_y).
 * Change window_generation when the source window pixels change.
 */
struct darwinos_fb_window_layers {
	struct darwinos_fb_layers cursor_frame;
	uint64_t window, window_underlay;
	int32_t window_x, window_y;
	uint32_t window_width, window_height, window_stride, window_underlay_stride;
	uint64_t window_generation;
};

#endif
