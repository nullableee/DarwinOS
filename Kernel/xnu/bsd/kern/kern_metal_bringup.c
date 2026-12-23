/*
 * kern_metal_bringup.c
 *
 * Bring-up scaffolding for the Metal graphics stack on darwinOS.
 */

#include <sys/param.h>
#include <sys/buf.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/proc.h>
#include <sys/errno.h>
#include <sys/darwinos_fb.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include <sys/mount.h>
#include <sys/kauth.h>
#include <libkern/copyio.h>
#include <kern/kalloc.h>
#include <console/video_console.h>
#include <mach/mach_types.h>
#include <mach/mach_vm.h>
#include <mach/vm_prot.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>

extern struct vc_info vinfo;
extern task_t current_task(void);
extern vm_map_t current_map(void);
struct pmap;
typedef struct pmap *pmap_t;
extern pmap_t get_task_pmap(task_t);
extern kern_return_t mach_vm_allocate(vm_map_t target, mach_vm_address_t *address, mach_vm_size_t size, int flags);
extern kern_return_t pmap_enter(pmap_t pmap, vm_map_offset_t vaddr, ppnum_t pn,
                                vm_prot_t prot, vm_prot_t fault_type,
                                unsigned int flags, boolean_t wired);

#ifndef VM_WIMG_WCOMB
#define VM_WIMG_WCOMB 0x6
#endif

extern const unsigned char mtl_tar_payload[];
extern const unsigned long MTL_TAR_PAYLOAD_LEN;
extern int kernel_mkdir(const char *path, int mode);
extern int kernel_symlink(const char *target, const char *linkpath);

extern void kprintf(const char *fmt, ...);
extern void delay(int usec);

/*
 * macOS IOKit IOAccelerator Hardware Acceleration Subsystem
 */

#define PCI_CONFIG_ADDR   0x0CF8
#define PCI_CONFIG_DATA   0x0CFC

#define VIRTIO_PCI_VENDOR 0x1AF4
#define VIRTIO_PCI_DEVICE_GPU 0x1050
#define VIRTIO_PCI_DEVICE_INPUT 0x1052

#define VIRTIO_PCI_CAP_COMMON_CFG 1
#define VIRTIO_PCI_CAP_NOTIFY_CFG 2
#define VIRTIO_PCI_CAP_DEVICE_CFG 4
#define VIRTIO_STATUS_ACKNOWLEDGE 1
#define VIRTIO_STATUS_DRIVER      2
#define VIRTIO_STATUS_DRIVER_OK   4
#define VIRTIO_STATUS_FEATURES_OK 8
#define VIRTIO_STATUS_FAILED      128
#define VIRTIO_F_VERSION_1_HI     1U
#define VIRTIO_GPU_F_VIRGL        (1U << 0)
#define VRING_DESC_F_NEXT         1
#define VRING_DESC_F_WRITE        2
#define VRING_AVAIL_F_NO_INTERRUPT 1
#define VIRTIO_GPU_FLAG_FENCE 1
#define VIRTIO_GPU_CMD_GET_DISPLAY_INFO 0x0100
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_2D 0x0101
#define VIRTIO_GPU_CMD_SET_SCANOUT 0x0103
#define VIRTIO_GPU_CMD_RESOURCE_FLUSH 0x0104
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D 0x0105
#define VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106
#define VIRTIO_GPU_CMD_CTX_CREATE 0x0200
#define VIRTIO_GPU_CMD_CTX_ATTACH_RESOURCE 0x0202
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_3D 0x0204
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D 0x0205
#define VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D 0x0206
#define VIRTIO_GPU_CMD_SUBMIT_3D 0x0207
#define VIRTIO_GPU_RESP_OK_NODATA 0x1100
#define VIRTIO_GPU_RESP_OK_DISPLAY_INFO 0x1101
#define VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM 2
#define VIRTIO_GPU_RESOURCE_FLAG_Y_0_TOP 1U
#define VIRTIO_GPU_MAX_SCANOUTS 16
#define VIRTIO_GPU_TEST_WIDTH 640
#define VIRTIO_GPU_TEST_HEIGHT 480
#define VIRTIO_GPU_SCANOUT_RESOURCE 1

/* VirGL wire constants from virgl_hw.h and virgl_protocol.h. */
#define VIRGL_FORMAT_B8G8R8A8_UNORM 1U
#define VIRGL_TEXTURE_2D 2U
#define VIRGL_BIND_RENDER_TARGET (1U << 1)
#define VIRGL_BIND_SAMPLER_VIEW (1U << 3)
#define VIRGL_CCMD_BLIT 16U
#define VIRGL_BLIT_WORDS 21U
#define VIRGL_BLIT_RGBA 0x0fU
/* A 1:1 linear BLIT uses the origin-aware FBO path rather than hosts
 * whose glCopyImageSubData fast path ignores Y_0_TOP for partial boxes. */
#define VIRGL_BLIT_LINEAR (1U << 8)
#define VIRGL_TEST_EDGE 32U
#define VIRGL_TEST_OVERLAY_START 5U /* non-centered: detect vertical reflection */
#define VIRGL_TEST_OVERLAY_SIZE (VIRGL_TEST_EDGE / 2)
#define VIRGL_TEST_CTX 1U
#define VIRGL_TEST_BOTTOM 1U
#define VIRGL_TEST_TOP 2U
#define VIRGL_TEST_OUTPUT 3U
#define VIRGL_TEST_ALPHA_TOP 4U
#define VIRGL_TEST_ALPHA_OUTPUT 5U
#define VIRGL_TEST_PAGES 5U
#define VIRGL_TEST_BYTES (VIRGL_TEST_EDGE * VIRGL_TEST_EDGE * sizeof(uint32_t))
#define VIRGL_LIVE_BASE 1U
#define VIRGL_LIVE_CURSOR 2U
#define VIRGL_LIVE_OUTPUT 3U
#define VIRGL_LIVE_WINDOW 4U
#define VIRGL_WINDOW_TEXTURE_W (2U * DARWINOS_FB_WINDOW_MAX_W)
#define VIRGL_WINDOW_TEXTURE_H (2U * DARWINOS_FB_WINDOW_MAX_H)
#define VIRGL_WINDOW_BYTES ((vm_size_t)VIRGL_WINDOW_TEXTURE_W * VIRGL_WINDOW_TEXTURE_H * sizeof(uint32_t))
#define VIRGL_CURSOR_VIEW 17U
#define VIRGL_WINDOW_VIEW 20U
#define VIRGL_CURSOR_TEXTURE_EDGE (2U * DARWINOS_FB_CURSOR_EDGE)

struct virtio_gpu_ctrl_hdr {
	uint32_t type;
	uint32_t flags;
	uint64_t fence_id;
	uint32_t ctx_id;
	uint32_t padding;
};

struct virtio_gpu_rect {
	uint32_t x, y, width, height;
};

struct virtio_gpu_display_info {
	struct virtio_gpu_ctrl_hdr header;
	struct {
		struct virtio_gpu_rect rect;
		uint32_t enabled, flags;
	} scanout[VIRTIO_GPU_MAX_SCANOUTS];
};

struct virtio_gpu_create_2d {
	struct virtio_gpu_ctrl_hdr header;
	uint32_t resource, format, width, height;
};

struct virtio_gpu_attach_backing {
	struct virtio_gpu_ctrl_hdr header;
	uint32_t resource, num_entries;
	uint64_t addr;
	uint32_t length, padding;
};

struct virtio_gpu_set_scanout {
	struct virtio_gpu_ctrl_hdr header;
	struct virtio_gpu_rect rect;
	uint32_t scanout, resource;
};

struct virtio_gpu_transfer_2d {
	struct virtio_gpu_ctrl_hdr header;
	struct virtio_gpu_rect rect;
	uint64_t offset;
	uint32_t resource, padding;
};

struct virtio_gpu_flush {
	struct virtio_gpu_ctrl_hdr header;
	struct virtio_gpu_rect rect;
	uint32_t resource, padding;
};

struct virtio_gpu_ctx_create {
	struct virtio_gpu_ctrl_hdr header;
	uint32_t name_length, context_init;
	char name[64];
};

struct virtio_gpu_ctx_resource {
	struct virtio_gpu_ctrl_hdr header;
	uint32_t resource, padding;
};

struct virtio_gpu_create_3d {
	struct virtio_gpu_ctrl_hdr header;
	uint32_t resource, target, format, bind, width, height, depth, array_size;
	uint32_t last_level, samples, flags, padding;
};

struct virgl_box {
	uint32_t x, y, z, width, height, depth;
};

struct virtio_gpu_transfer_3d {
	struct virtio_gpu_ctrl_hdr header;
	struct virgl_box box;
	uint64_t offset;
	uint32_t resource, level, stride, layer_stride;
};

struct virgl_blit_region {
	uint32_t resource, level, format;
	struct virgl_box box;
};

struct virgl_blit {
	uint32_t command, flags, scissor_min, scissor_max;
	struct virgl_blit_region dst, src;
};

struct virtio_gpu_submit_blits {
	struct virtio_gpu_ctrl_hdr header;
	uint32_t size, padding;
	struct virgl_blit blits[2];
};

struct virtio_pci_common_cfg {
	uint32_t device_feature_select;
	uint32_t device_feature;
	uint32_t driver_feature_select;
	uint32_t driver_feature;
	uint16_t config_msix_vector;
	uint16_t num_queues;
	uint8_t  device_status;
	uint8_t  config_generation;
	uint16_t queue_select;
	uint16_t queue_size;
	uint16_t queue_msix_vector;
	uint16_t queue_enable;
	uint16_t queue_notify_off;
	uint32_t queue_desc_lo;
	uint32_t queue_desc_hi;
	uint32_t queue_avail_lo;
	uint32_t queue_avail_hi;
	uint32_t queue_used_lo;
	uint32_t queue_used_hi;
} __attribute__((packed));

struct vring_desc {
	uint64_t addr;
	uint32_t len;
	uint16_t flags;
	uint16_t next;
} __attribute__((packed));

struct vring_avail {
	uint16_t flags;
	uint16_t idx;
	uint16_t ring[64];
} __attribute__((packed));

struct vring_used_elem {
	uint32_t id;
	uint32_t len;
} __attribute__((packed));

struct vring_used {
	uint16_t flags;
	uint16_t idx;
	struct vring_used_elem ring[64];
} __attribute__((packed));

#define VIRTIO_GPU_DESC_OFFSET     0
#define VIRTIO_GPU_AVAIL_OFFSET 1024
#define VIRTIO_GPU_USED_OFFSET  2048
#define VIRTIO_GPU_REQ_OFFSET   3072
#define VIRTIO_GPU_REPLY_OFFSET 3584

_Static_assert(sizeof(struct virtio_gpu_submit_blits) <=
    VIRTIO_GPU_REPLY_OFFSET - VIRTIO_GPU_REQ_OFFSET, "control request fits in DMA page");
_Static_assert(VIRTIO_GPU_REPLY_OFFSET + sizeof(struct virtio_gpu_display_info) <= PAGE_SIZE,
    "control response fits in DMA page");
_Static_assert(sizeof(struct virgl_blit) == (VIRGL_BLIT_WORDS + 1) * sizeof(uint32_t), "VirGL BLIT wire size");
_Static_assert(VIRGL_TEST_BYTES <= PAGE_SIZE, "VirGL test texture fits in one page");

struct virtio_gpu_queue {
	vm_offset_t page;
	uint64_t phys;
	uint16_t size;
	volatile uint16_t *notify;
};

typedef struct {
	uint32_t pci_vendor;
	uint32_t pci_device;
	uint32_t bar0_phys;
	uint32_t bar2_phys;
	uint32_t bar4_phys;
	uint32_t num_queues;
	uint32_t queue_size;
	uint32_t venus_supported;
	uint32_t is_active;
} IOAccelDeviceInfo;

static IOAccelDeviceInfo g_ioaccel;
static struct {
	struct virtio_gpu_queue queue;
	volatile struct virtio_pci_common_cfg *common;
	vm_offset_t pixels;
	uint32_t width, height;
	unsigned busy;
	unsigned updates;
	boolean_t failed;
} g_virtio_fb;

static struct {
	struct virtio_gpu_queue queue;
	volatile struct virtio_pci_common_cfg *common;
	vm_offset_t base, cursor, output, window;
	struct virtio_gpu_rect last_window_rect;
	int32_t last_window_x, last_window_y;
	uint32_t texture_width, texture_height, texture_stride;
	uint64_t texture_generation, texture_src;
	boolean_t last_window, window_ready, window_reported;
	uint32_t width, height;
	int32_t last_x, last_y;
	unsigned busy, frames;
	boolean_t last_cursor, readback, failed;
	boolean_t direct_enabled, last_direct, direct_reported, retained_reported;
	uint64_t last_direct_base;
	unsigned direct_test_fail_after, direct_test_successes;
} g_virgl_fb;

extern vm_offset_t io_map_spec(vm_map_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern kern_return_t kmem_alloc_contig(vm_map_t map, vm_offset_t *addrp, vm_size_t size,
                                       vm_offset_t mask, ppnum_t max_pnum, ppnum_t pnum_mask,
                                       int flags, vm_tag_t tag);
extern vm_map_t kernel_map;
extern addr64_t kvtophys(vm_offset_t va);

static inline uint32_t
pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset)
{
	uint32_t address = (uint32_t)((1U << 31) | ((uint32_t)bus << 16) |
	    ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (offset & 0xfc));
	__asm__ volatile("outl %0, %w1" : : "a"(address), "Nd"(PCI_CONFIG_ADDR));
	uint32_t value;
	__asm__ volatile("inl %w1, %0" : "=a"(value) : "Nd"(PCI_CONFIG_DATA));
	return value;
}

static inline void
pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val)
{
	uint32_t address = (uint32_t)((1U << 31) | ((uint32_t)bus << 16) |
	    ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (offset & 0xfc));
	__asm__ volatile("outl %0, %w1" : : "a"(address), "Nd"(PCI_CONFIG_ADDR));
	__asm__ volatile("outl %0, %w1" : : "a"(val), "Nd"(PCI_CONFIG_DATA));
}

static inline uint8_t inb(uint16_t port) {
	uint8_t data;
	__asm__ volatile("inb %w1, %b0" : "=a"(data) : "Nd"(port));
	return data;
}

static inline void outb(uint16_t port, uint8_t data) {
	__asm__ volatile("outb %b0, %w1" : : "a"(data), "Nd"(port));
}

static int g_mouse_x = 640;
static int g_mouse_y = 400;
static int g_mouse_buttons = 0;
static int g_mouse_has_moved = 0;
static uint8_t ps2_packet[3];
static int ps2_packet_idx = 0;

static uint8_t g_ps2_kbd_queue[128];
static int g_ps2_kbd_head = 0, g_ps2_kbd_tail = 0;

void
ps2_keyboard_enqueue_scancode(uint8_t scancode)
{
	int next = (g_ps2_kbd_head + 1) % 128;
	if (next != g_ps2_kbd_tail) {
		g_ps2_kbd_queue[g_ps2_kbd_head] = scancode;
		g_ps2_kbd_head = next;
		kprintf("KBD_QUEUE: 0x%02x\n", scancode);
	}
}

static void
ps2_mouse_handle_byte(uint8_t b)
{
	if (ps2_packet_idx == 0) {
		/* Byte 0 must have Bit 3 set to 1 */
		if ((b & 0x08) != 0x08) {
			ps2_keyboard_enqueue_scancode(b);
			return;
		}
		ps2_packet[0] = b;
		ps2_packet_idx = 1;
		return;
	}
	if (ps2_packet_idx == 1) {
		ps2_packet[1] = b;
		ps2_packet_idx = 2;
		return;
	}
	if (ps2_packet_idx == 2) {
		ps2_packet_idx = 0;

		uint8_t b0 = ps2_packet[0];
		uint8_t b1 = ps2_packet[1];
		uint8_t b2 = b;

		/* If hardware overflow occurred on either axis, discard to avoid wild jumps */
		if (b0 & 0xC0) {
			return;
		}

		/* Full 9-bit two's complement sign extension for standard PS/2 */
		int dx = (int)b1;
		if (b0 & 0x10) {
			dx -= 256;
		}

		int dy = (int)b2;
		if (b0 & 0x20) {
			dy -= 256;
		}
		dy = -dy; /* PS/2 Y is positive upwards, screen Y is downwards */

		g_mouse_x += dx;
		g_mouse_y += dy;
		if (g_mouse_x < 0) g_mouse_x = 0;
		if (g_mouse_x >= 1280) g_mouse_x = 1279;
		if (g_mouse_y < 0) g_mouse_y = 0;
		if (g_mouse_y >= 800) g_mouse_y = 799;

		g_mouse_buttons = b0 & 0x07;
		g_mouse_has_moved = 1;
	}
}

static uint64_t
virtio_pci_read_bar(uint8_t bus, uint8_t slot, uint8_t func, unsigned bar)
{
	if (bar >= 6) {
		return 0;
	}

	uint32_t lo = pci_read32(bus, slot, func, 0x10 + bar * 4);
	unsigned type = lo & 0x07;
	if (type == 0) {
		return lo & ~0x0fU;
	}
	if (type == 4 && bar < 5) {
		uint32_t hi = pci_read32(bus, slot, func, 0x14 + bar * 4);
		return ((uint64_t)hi << 32) | (lo & ~0x0fU);
	}
	return 0;
}

static boolean_t
virtio_gpu_reset(volatile struct virtio_pci_common_cfg *common)
{
	common->device_status = 0;
	for (unsigned retries = 0; retries < 1000; retries++) {
		if (common->device_status == 0) {
			return TRUE;
		}
		delay(50);
	}
	return FALSE;
}

/* Independent modern VirtIO input transport. This polling driver consumes only a
 * tablet with ABS_X and ABS_Y; a VirtIO keyboard or relative mouse has the same
 * PCI ID and must not be reset or claimed. PS/2 remains the keyboard transport. */
enum {
	VI_EV_SYN = 0, VI_EV_KEY = 1, VI_EV_ABS = 3, VI_SYN_REPORT = 0,
	VI_BTN_LEFT = 0x110, VI_BTN_RIGHT = 0x111, VI_BTN_MIDDLE = 0x112,
	VI_CFG_EV_BITS = 0x11, VI_CFG_ABS_INFO = 0x12,
	VI_QUEUE_MAX = 64, VI_EVENT_OFFSET = VIRTIO_GPU_REQ_OFFSET,
};
struct vi_event { uint16_t type, code; int32_t value; };
/* QEMU advertises the config header plus its largest implemented data item,
 * not necessarily the ABI's theoretical 128-byte union. Map/access only this prefix. */
struct vi_config {
	uint8_t select, subsel, size, reserved[5];
	union { uint8_t mask[1]; struct { int32_t min, max, fuzz, flat, res; } axis; } u;
};
_Static_assert(sizeof(struct vi_config) == 28, "input config prefix through ABS_INFO");
_Static_assert(sizeof(struct vi_event) == 8, "virtio input wire event");
_Static_assert(VI_EVENT_OFFSET + VI_QUEUE_MAX * sizeof(struct vi_event) <= PAGE_SIZE, "tablet DMA page");

static struct {
	struct virtio_gpu_queue q;
	volatile struct virtio_pci_common_cfg *common;
	uint16_t consumed;
	int32_t min[2], max[2];
	uint32_t pos[2], pending[2], buttons, pending_buttons;
} g_tablet;
static unsigned g_mouse_poll_busy;

static vm_offset_t
vi_map(uint64_t phys, size_t bytes)
{
	vm_offset_t base = io_map_spec(trunc_page(phys), round_page((phys & PAGE_MASK) + bytes), VM_WIMG_IO);
	return base ? base + (phys & PAGE_MASK) : 0;
}

static boolean_t
vi_axis(volatile struct vi_config *cfg, volatile struct virtio_pci_common_cfg *common,
    unsigned axis, int32_t *lo, int32_t *hi)
{
	for (unsigned try = 0; try < 4; try++) {
		cfg->select = VI_CFG_ABS_INFO;
		cfg->subsel = (uint8_t)axis;
		uint8_t gen = common->config_generation;
		if (cfg->size < sizeof(cfg->u.axis)) return FALSE;
		int32_t a = cfg->u.axis.min, b = cfg->u.axis.max;
		if (gen != common->config_generation) continue;
		if (b <= a || (int64_t)b - a > INT32_MAX) return FALSE;
		*lo = a; *hi = b;
		return TRUE;
	}
	return FALSE;
}

static boolean_t
vi_probe(uint8_t bus, uint8_t slot, uint8_t fn)
{
	uint64_t phys[5] = {};
	uint32_t notify_len = 0, multiplier = 0;
	uint8_t cap = pci_read32(bus, slot, fn, 0x34) & 0xff;
	for (unsigned n = 0; cap >= 0x40 && !(cap & 3) && n < 48; n++) {
		uint32_t h = pci_read32(bus, slot, fn, cap);
		uint8_t size = h >> 16, kind = h >> 24;
		if ((h & 255) == 9 && cap + size <= 256 && size >= 16 &&
		    (kind == VIRTIO_PCI_CAP_COMMON_CFG || kind == VIRTIO_PCI_CAP_NOTIFY_CFG || kind == VIRTIO_PCI_CAP_DEVICE_CFG)) {
			unsigned bar = pci_read32(bus, slot, fn, cap + 4) & 255;
			uint32_t off = pci_read32(bus, slot, fn, cap + 8), len = pci_read32(bus, slot, fn, cap + 12);
			uint64_t base = virtio_pci_read_bar(bus, slot, fn, bar);
			if (!phys[kind] && base && base <= UINT64_MAX - off - len && !(off & 3)) {
				if (kind == VIRTIO_PCI_CAP_COMMON_CFG && len >= sizeof(struct virtio_pci_common_cfg))
					phys[kind] = base + off;
				else if (kind == VIRTIO_PCI_CAP_DEVICE_CFG && len >= sizeof(struct vi_config))
					phys[kind] = base + off;
				else if (kind == VIRTIO_PCI_CAP_NOTIFY_CFG && size >= 20 && len >= sizeof(uint16_t)) {
					phys[kind] = base + off;
					notify_len = len;
					multiplier = pci_read32(bus, slot, fn, cap + 16);
				}
			}
		}
		cap = (h >> 8) & 255;
	}
	if (!phys[1] || !phys[2] || !phys[4]) return FALSE;
	uint32_t command = pci_read32(bus, slot, fn, 4) & 0xffff;
	pci_write32(bus, slot, fn, 4, command | 2); /* MMIO for identification. */
	volatile struct vi_config *cfg = (volatile struct vi_config *)vi_map(phys[4], sizeof(*cfg));
	if (!cfg) return FALSE;
	cfg->select = VI_CFG_EV_BITS; cfg->subsel = VI_EV_ABS;
	if (!cfg->size || (cfg->u.mask[0] & 3) != 3) return FALSE;

	volatile struct virtio_pci_common_cfg *common =
	    (volatile struct virtio_pci_common_cfg *)vi_map(phys[1], sizeof(*common));
	if (!common || !virtio_gpu_reset(common)) return FALSE;
	/* Poll this device only: enable bus mastering and mask its legacy INTx. */
	pci_write32(bus, slot, fn, 4, command | 0x406);
	vm_offset_t page = 0;
	common->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
	common->device_status |= VIRTIO_STATUS_DRIVER;
	common->device_feature_select = 1;
	if (!(common->device_feature & VIRTIO_F_VERSION_1_HI)) goto fail;
	common->driver_feature_select = 0; common->driver_feature = 0;
	common->driver_feature_select = 1; common->driver_feature = VIRTIO_F_VERSION_1_HI;
	common->device_status |= VIRTIO_STATUS_FEATURES_OK;
	if (!(common->device_status & VIRTIO_STATUS_FEATURES_OK) ||
	    !vi_axis(cfg, common, 0, &g_tablet.min[0], &g_tablet.max[0]) ||
	    !vi_axis(cfg, common, 1, &g_tablet.min[1], &g_tablet.max[1])) goto fail;

	common->queue_select = 0; /* eventq, device writes one event per descriptor */
	uint16_t size = common->queue_size;
	if (!common->num_queues || size < 4 || (size & (size - 1)) || common->queue_enable) goto fail;
	if (size > VI_QUEUE_MAX) size = VI_QUEUE_MAX;
	uint64_t noff = (uint64_t)common->queue_notify_off * multiplier;
	if ((noff & 1) || noff > notify_len - sizeof(uint16_t)) goto fail;
	volatile uint16_t *notify = (volatile uint16_t *)vi_map(phys[2] + noff, sizeof(*notify));
	if (!notify || kmem_alloc_contig(kernel_map, &page, PAGE_SIZE, 0, 0, 0, 0,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) goto fail;
	bzero((void *)page, PAGE_SIZE);
	uint64_t pa = kvtophys(page);
	struct vring_desc *desc = (struct vring_desc *)(page + VIRTIO_GPU_DESC_OFFSET);
	struct vring_avail *avail = (struct vring_avail *)(page + VIRTIO_GPU_AVAIL_OFFSET);
	avail->flags = VRING_AVAIL_F_NO_INTERRUPT;
	for (uint16_t i = 0; i < size; i++) {
		desc[i].addr = pa + VI_EVENT_OFFSET + i * sizeof(struct vi_event);
		desc[i].len = sizeof(struct vi_event);
		desc[i].flags = VRING_DESC_F_WRITE;
		avail->ring[i] = i;
	}
	__sync_synchronize();
	avail->idx = size;
	common->queue_size = size;
	uint64_t da = pa + VIRTIO_GPU_DESC_OFFSET, aa = pa + VIRTIO_GPU_AVAIL_OFFSET, ua = pa + VIRTIO_GPU_USED_OFFSET;
	common->queue_desc_lo = (uint32_t)da; common->queue_desc_hi = (uint32_t)(da >> 32);
	common->queue_avail_lo = (uint32_t)aa; common->queue_avail_hi = (uint32_t)(aa >> 32);
	common->queue_used_lo = (uint32_t)ua; common->queue_used_hi = (uint32_t)(ua >> 32);
	__sync_synchronize();
	common->queue_enable = 1;
	common->device_status |= VIRTIO_STATUS_DRIVER_OK;
	if (!(common->device_status & VIRTIO_STATUS_DRIVER_OK)) goto fail;
	g_tablet.q = (struct virtio_gpu_queue){page, pa, size, notify};
	for (unsigned i = 0; i < 2; i++)
		g_tablet.pos[i] = g_tablet.pending[i] = (uint32_t)((int64_t)g_tablet.max[i] - g_tablet.min[i] + 1) / 2;
	g_tablet.common = common;
	__sync_synchronize();
	*notify = 0;
	kprintf("VirtIO input: absolute tablet ready at PCI %02x:%02x.%u X=%d..%d Y=%d..%d queue=%u\n",
	    bus, slot, fn, g_tablet.min[0], g_tablet.max[0], g_tablet.min[1], g_tablet.max[1], size);
	return TRUE;

fail:
	common->device_status |= VIRTIO_STATUS_FAILED;
	if (virtio_gpu_reset(common) && page) kmem_free(kernel_map, page, PAGE_SIZE);
	kprintf("VirtIO input: tablet initialization failed; retaining PS/2 pointer\n");
	return FALSE;
}

static void
vi_init(void)
{
	for (uint8_t b = 0; b < 4; b++) for (uint8_t s = 0; s < 32; s++) {
		uint32_t id = pci_read32(b, s, 0, 0);
		if ((id & 0xffff) == 0xffff) continue;
		unsigned functions = (pci_read32(b, s, 0, 0x0c) & (1U << 23)) ? 8 : 1;
		for (uint8_t f = 0; f < functions; f++) {
			if (f) id = pci_read32(b, s, f, 0);
			if (id == ((uint32_t)VIRTIO_PCI_DEVICE_INPUT << 16 | VIRTIO_PCI_VENDOR) && vi_probe(b, s, f)) return;
		}
	}
}

/* SYN_REPORT commits complete coordinates/buttons. Coalesce motion, but return
 * at each button edge: a press and release between two polls must not disappear. */
static void
vi_poll(boolean_t *moved)
{
	if (!g_tablet.common) return;
	const struct virtio_gpu_queue *q = &g_tablet.q;
	volatile struct vring_used *used = (volatile struct vring_used *)(q->page + VIRTIO_GPU_USED_OFFSET);
	struct vring_avail *avail = (struct vring_avail *)(q->page + VIRTIO_GPU_AVAIL_OFFSET);
	volatile struct vi_event *events = (volatile struct vi_event *)(q->page + VI_EVENT_OFFSET);
	uint16_t end = used->idx, count = (uint16_t)(end - g_tablet.consumed), offered = avail->idx;
	if ((g_tablet.common->device_status & (VIRTIO_STATUS_FAILED | 64 /* DEVICE_NEEDS_RESET */)) || count > q->size) goto failed;
	if (!count) return;
	__sync_synchronize(); /* Acquire device-published events before reading them. */
	uint64_t retired = 0;
	for (uint16_t n = 0; n < count; n++) {
		uint16_t slot = g_tablet.consumed & (q->size - 1);
		uint32_t id = used->ring[slot].id;
		if (id >= q->size || used->ring[slot].len != sizeof(struct vi_event) ||
		    (retired & (1ULL << id))) goto failed;
		retired |= 1ULL << id;
		uint16_t type = events[id].type, code = events[id].code;
		int32_t value = events[id].value;
		boolean_t edge = FALSE;
		if (type == VI_EV_ABS && code < 2) {
			int32_t v = MAX(g_tablet.min[code], MIN(value, g_tablet.max[code]));
			g_tablet.pending[code] = (uint32_t)((int64_t)v - g_tablet.min[code]);
		} else if (type == VI_EV_KEY && code >= VI_BTN_LEFT && code <= VI_BTN_MIDDLE) {
			uint32_t bit = 1U << (code - VI_BTN_LEFT);
			if (value) g_tablet.pending_buttons |= bit; else g_tablet.pending_buttons &= ~bit;
		} else if (type == VI_EV_SYN && code == VI_SYN_REPORT) {
			edge = g_tablet.buttons != g_tablet.pending_buttons;
			if (edge || g_tablet.pos[0] != g_tablet.pending[0] || g_tablet.pos[1] != g_tablet.pending[1]) *moved = TRUE;
			g_tablet.pos[0] = g_tablet.pending[0];
			g_tablet.pos[1] = g_tablet.pending[1];
			g_tablet.buttons = g_tablet.pending_buttons;
		}
		g_tablet.consumed++;
		avail->ring[offered++ & (q->size - 1)] = (uint16_t)id;
		if (edge) break;
	}
	__sync_synchronize();
	avail->idx = offered;
	__sync_synchronize();
	*q->notify = 0;
	return;

failed:
	/* No more accesses to this ring. Keep its page pinned if DMA cannot be stopped. */
	if (virtio_gpu_reset(g_tablet.common)) kmem_free(kernel_map, q->page, PAGE_SIZE);
	g_tablet.common = NULL;
	kprintf("VirtIO input: invalid event queue; using PS/2 pointer\n");
}

static boolean_t
virtio_gpu_request(const struct virtio_gpu_queue *queue, const void *message, uint32_t length,
    uint32_t expected_type, uint32_t reply_length)
{
	struct vring_desc *desc = (struct vring_desc *)(queue->page + VIRTIO_GPU_DESC_OFFSET);
	struct vring_avail *avail = (struct vring_avail *)(queue->page + VIRTIO_GPU_AVAIL_OFFSET);
	volatile struct vring_used *used = (volatile struct vring_used *)(queue->page + VIRTIO_GPU_USED_OFFSET);
	struct virtio_gpu_ctrl_hdr *request = (struct virtio_gpu_ctrl_hdr *)(queue->page + VIRTIO_GPU_REQ_OFFSET);
	struct virtio_gpu_ctrl_hdr *reply = (struct virtio_gpu_ctrl_hdr *)(queue->page + VIRTIO_GPU_REPLY_OFFSET);
	uint16_t index = avail->idx;
	uint16_t next = index + 1;
	unsigned slot = index % queue->size;
	if (used->idx != index || length < sizeof(*request) ||
	    length > VIRTIO_GPU_REPLY_OFFSET - VIRTIO_GPU_REQ_OFFSET ||
	    reply_length < sizeof(*reply) || reply_length > PAGE_SIZE - VIRTIO_GPU_REPLY_OFFSET) {
		return FALSE;
	}

	bcopy(message, request, length);
	request->flags = VIRTIO_GPU_FLAG_FENCE;
	request->fence_id = (uint64_t)index + 1;
	bzero(reply, reply_length);
	desc[0] = (struct vring_desc){ queue->phys + VIRTIO_GPU_REQ_OFFSET, length, VRING_DESC_F_NEXT, 1 };
	desc[1] = (struct vring_desc){ queue->phys + VIRTIO_GPU_REPLY_OFFSET, reply_length, VRING_DESC_F_WRITE, 0 };
	avail->ring[slot] = 0;
	__sync_synchronize();
	avail->idx = next;
	__sync_synchronize();
	*queue->notify = 0;

	for (unsigned retries = 0; used->idx == index && retries < 5000; retries++) {
		delay(50);
	}
	__sync_synchronize();
	boolean_t complete = used->idx == next && used->ring[slot].id == 0;
	uint32_t written = complete ? used->ring[slot].len : 0;
	boolean_t ok = complete && written == reply_length && reply->type == expected_type &&
	    (reply->flags & VIRTIO_GPU_FLAG_FENCE) && reply->fence_id == request->fence_id;
	if (index < 8 || !ok) {
		kprintf("IOAccelerator: command=0x%04x response=0x%04x used_idx=%u length=%u\n",
		    request->type, complete ? reply->type : 0, used->idx, written);
	}
	return ok;
}

static void
virtio_gpu_fill_test_pattern(vm_offset_t pixels)
{
	static const uint32_t colors[] = { 0x00e65252, 0x0038c87a, 0x004f83ee, 0x00f6cb56 };
	uint32_t *buffer = (uint32_t *)pixels;
	for (unsigned y = 0; y < VIRTIO_GPU_TEST_HEIGHT; y++) {
		for (unsigned x = 0; x < VIRTIO_GPU_TEST_WIDTH; x++) {
			unsigned quadrant = 2 * (y >= VIRTIO_GPU_TEST_HEIGHT / 2) + (x >= VIRTIO_GPU_TEST_WIDTH / 2);
			buffer[y * VIRTIO_GPU_TEST_WIDTH + x] = ((x / 32 + y / 32) & 1) ?
			    colors[quadrant] : (colors[quadrant] >> 1) & 0x007f7f7f;
		}
	}
}

static boolean_t
virtio_gpu_create_scanout(const struct virtio_gpu_queue *queue, unsigned scanout, vm_offset_t pixels,
    uint32_t width, uint32_t height)
{
	struct virtio_gpu_create_2d create = {
		.header.type = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D,
		.resource = VIRTIO_GPU_SCANOUT_RESOURCE, .format = VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM,
		.width = width, .height = height,
	};
	struct virtio_gpu_attach_backing attach = {
		.header.type = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING,
		.resource = VIRTIO_GPU_SCANOUT_RESOURCE, .num_entries = 1,
		.addr = kvtophys(pixels), .length = width * height * sizeof(uint32_t),
	};
	struct virtio_gpu_set_scanout set_scanout = {
		.header.type = VIRTIO_GPU_CMD_SET_SCANOUT,
		.rect = { .width = width, .height = height }, .scanout = scanout,
		.resource = VIRTIO_GPU_SCANOUT_RESOURCE,
	};
	uint32_t response_size = sizeof(struct virtio_gpu_ctrl_hdr);
	return virtio_gpu_request(queue, &create, sizeof(create), VIRTIO_GPU_RESP_OK_NODATA, response_size) &&
	       virtio_gpu_request(queue, &attach, sizeof(attach), VIRTIO_GPU_RESP_OK_NODATA, response_size) &&
	       virtio_gpu_request(queue, &set_scanout, sizeof(set_scanout), VIRTIO_GPU_RESP_OK_NODATA, response_size);
}

static boolean_t
virtio_gpu_update(const struct virtio_gpu_queue *queue, struct virtio_gpu_rect rect, uint32_t pitch)
{
	struct virtio_gpu_transfer_2d transfer = {
		.header.type = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D,
		.rect = rect, .resource = VIRTIO_GPU_SCANOUT_RESOURCE,
		.offset = (uint64_t)rect.y * pitch + rect.x * sizeof(uint32_t),
	};
	struct virtio_gpu_flush flush = {
		.header.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH,
		.rect = rect, .resource = VIRTIO_GPU_SCANOUT_RESOURCE,
	};
	uint32_t response_size = sizeof(struct virtio_gpu_ctrl_hdr);
	return virtio_gpu_request(queue, &transfer, sizeof(transfer), VIRTIO_GPU_RESP_OK_NODATA, response_size) &&
	       virtio_gpu_request(queue, &flush, sizeof(flush), VIRTIO_GPU_RESP_OK_NODATA, response_size);
}

static boolean_t
virgl_create_resource(const struct virtio_gpu_queue *queue, uint32_t id, vm_offset_t pixels,
    uint32_t width, uint32_t height)
{
	struct virtio_gpu_create_3d create = {
		.header = { .type = VIRTIO_GPU_CMD_RESOURCE_CREATE_3D, .ctx_id = VIRGL_TEST_CTX },
		.resource = id, .target = VIRGL_TEXTURE_2D, .format = VIRGL_FORMAT_B8G8R8A8_UNORM,
		.bind = VIRGL_BIND_RENDER_TARGET | VIRGL_BIND_SAMPLER_VIEW,
		.width = width, .height = height, .depth = 1, .array_size = 1,
		.flags = VIRTIO_GPU_RESOURCE_FLAG_Y_0_TOP,
	};
	struct virtio_gpu_ctx_resource ctx_attach = {
		.header = { .type = VIRTIO_GPU_CMD_CTX_ATTACH_RESOURCE, .ctx_id = VIRGL_TEST_CTX },
		.resource = id,
	};
	struct virtio_gpu_attach_backing attach = {
		.header.type = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING,
		.resource = id, .num_entries = 1, .addr = pixels ? kvtophys(pixels) : 0,
		.length = width * height * sizeof(uint32_t),
	};
	return virtio_gpu_request(queue, &create, sizeof(create), VIRTIO_GPU_RESP_OK_NODATA, sizeof(create.header)) &&
	       virtio_gpu_request(queue, &ctx_attach, sizeof(ctx_attach), VIRTIO_GPU_RESP_OK_NODATA, sizeof(ctx_attach.header)) &&
	       (!pixels || virtio_gpu_request(queue, &attach, sizeof(attach), VIRTIO_GPU_RESP_OK_NODATA, sizeof(attach.header)));
}

static boolean_t
virgl_transfer(const struct virtio_gpu_queue *queue, uint32_t resource, uint32_t type,
    struct virtio_gpu_rect rect, uint32_t width, uint32_t height)
{
	uint32_t pitch = width * sizeof(uint32_t);
	struct virtio_gpu_transfer_3d transfer = {
		.header = { .type = type, .ctx_id = VIRGL_TEST_CTX },
		.box = { .x = rect.x, .y = rect.y, .width = rect.width, .height = rect.height, .depth = 1 },
		.offset = (uint64_t)rect.y * pitch + rect.x * sizeof(uint32_t),
		.resource = resource, .stride = pitch, .layer_stride = pitch * height,
	};
	return virtio_gpu_request(queue, &transfer, sizeof(transfer), VIRTIO_GPU_RESP_OK_NODATA, sizeof(transfer.header));
}

static boolean_t
virgl_test_resource(const struct virtio_gpu_queue *queue, uint32_t id, vm_offset_t pixels)
{
	return virgl_create_resource(queue, id, pixels, VIRGL_TEST_EDGE, VIRGL_TEST_EDGE);
}

static boolean_t
virgl_test_transfer(const struct virtio_gpu_queue *queue, uint32_t resource, uint32_t type)
{
	struct virtio_gpu_rect rect = { .width = VIRGL_TEST_EDGE, .height = VIRGL_TEST_EDGE };
	return virgl_transfer(queue, resource, type, rect, rect.width, rect.height);
}

#define VIRGL_CMD(command, object, count) ((command) | ((object) << 8) | ((count) << 16))
#define VIRGL_CREATE(object, count) VIRGL_CMD(1, object, count)
#define VIRGL_BIND(object) VIRGL_CMD(2, object, 1)

enum {
	VIRGL_OBJECT_BLEND = 1, VIRGL_OBJECT_RASTERIZER, VIRGL_OBJECT_DSA, VIRGL_OBJECT_SHADER,
	VIRGL_OBJECT_VERTEX_ELEMENTS, VIRGL_OBJECT_SAMPLER_VIEW, VIRGL_OBJECT_SAMPLER_STATE,
	VIRGL_OBJECT_SURFACE,
};
enum {
	VIRGL_CCMD_SET_VIEWPORT = 4, VIRGL_CCMD_SET_FRAMEBUFFER = 5, VIRGL_CCMD_DRAW_VBO = 8,
	VIRGL_CCMD_SET_SAMPLER_VIEWS = 10, VIRGL_CCMD_BIND_SAMPLER_STATES = 18, VIRGL_CCMD_BIND_SHADER = 31,
};

static boolean_t
virgl_submit_words(const struct virtio_gpu_queue *queue, const uint32_t *words, size_t count)
{
	struct {
		struct virtio_gpu_ctrl_hdr header;
		uint32_t size, padding;
		uint32_t words[120];
	} submit = {
		.header = { .type = VIRTIO_GPU_CMD_SUBMIT_3D, .ctx_id = VIRGL_TEST_CTX },
		.size = count * sizeof(*words),
	};
	if (count > sizeof(submit.words) / sizeof(*submit.words)) {
		return FALSE;
	}
	bcopy(words, submit.words, submit.size);
	return virtio_gpu_request(queue, &submit, sizeof(submit.header) + 8 + submit.size,
	    VIRTIO_GPU_RESP_OK_NODATA, sizeof(submit.header));
}

static boolean_t
virgl_test_shader(const struct virtio_gpu_queue *queue, uint32_t handle, uint32_t stage, const char *text, uint32_t bytes)
{
	uint32_t words[120] = {0};
	uint32_t dwords = (bytes + 3) / 4;
	if (dwords + 6 > sizeof(words) / sizeof(*words)) {
		return FALSE;
	}
	words[0] = VIRGL_CREATE(VIRGL_OBJECT_SHADER, 5 + dwords);
	words[1] = handle;
	words[2] = stage;
	words[3] = bytes;
	words[4] = 300;
	bcopy(text, &words[6], bytes);
	return virgl_submit_words(queue, words, dwords + 6);
}

static boolean_t
virgl_alpha_setup(const struct virtio_gpu_queue *queue, uint32_t target, uint32_t texture)
{
	enum {
		blend = 11, rasterizer, dsa, vs, fs, elements, view = VIRGL_CURSOR_VIEW, sampler, surface,
		vertex_stage = 0, fragment_stage = 1,
	};
	const char vs_text[] =
	    "VERT\n"
	    "DCL SV[0], VERTEXID\n"
	    "DCL OUT[0], POSITION\n"
	    "DCL OUT[1], GENERIC[0]\n"
	    "DCL TEMP[0]\n"
	    "IMM[0] UINT32 {1, 0, 0, 0}\n"
	    "IMM[1] FLT32 {0.5, -0.5, 0.0, 1.0}\n"
	    "0: AND TEMP[0].x, SV[0].xxxx, IMM[0].xxxx\n"
	    "1: USHR TEMP[0].y, SV[0].xxxx, IMM[0].xxxx\n"
	    "2: U2F TEMP[0].xy, TEMP[0].xyxy\n"
	    "3: ADD OUT[0].xy, TEMP[0].xyxy, -IMM[1].xxxx\n"
	    "4: MOV OUT[0].zw, IMM[1].zzzw\n"
	    "5: MAD OUT[1].xy, TEMP[0].xyxy, IMM[1].xyxy, IMM[1].zwzw\n"
	    "6: MOV OUT[1].zw, IMM[1].zzzw\n"
	    "7: END\n";
	const char fs_text[] =
	    "FRAG\n"
	    "DCL IN[0], GENERIC[0], LINEAR\n"
	    "DCL OUT[0], COLOR\n"
	    "DCL SAMP[0]\n"
	    "DCL SVIEW[0], 2D, FLOAT\n"
	    "0: TEX OUT[0], IN[0], SAMP[0], 2D\n"
	    "1: END\n";
	_Static_assert((sizeof(vs_text) + 3) / 4 + 6 <= 120, "VirGL vertex shader command fits queue");
	_Static_assert((sizeof(fs_text) + 3) / 4 + 6 <= 120, "VirGL fragment shader command fits queue");
	/* RGB uses SRC_ALPHA / INV_SRC_ALPHA, alpha uses ONE / INV_SRC_ALPHA. */
	const uint32_t blend_target = 1U | (3U << 4) | (0x13U << 9) |
	    (1U << 17) | (0x13U << 22) | (VIRGL_BLIT_RGBA << 27);
	/* These are IEEE 754 words. Kernel code does not perform floating-point arithmetic. */
	const uint32_t one = 0x3f800000;
	const uint32_t setup[] = {
		VIRGL_CREATE(VIRGL_OBJECT_BLEND, 11), blend, 0, 0, blend_target, 0, 0, 0, 0, 0, 0, 0,
		VIRGL_BIND(VIRGL_OBJECT_BLEND), blend,
		VIRGL_CREATE(VIRGL_OBJECT_RASTERIZER, 9), rasterizer, (1U << 1) | (1U << 29), one, 0, 0, one, 0, 0, 0,
		VIRGL_BIND(VIRGL_OBJECT_RASTERIZER), rasterizer,
		VIRGL_CREATE(VIRGL_OBJECT_DSA, 5), dsa, 0, 0, 0, 0,
		VIRGL_BIND(VIRGL_OBJECT_DSA), dsa,
		VIRGL_CREATE(VIRGL_OBJECT_VERTEX_ELEMENTS, 1), elements,
		VIRGL_BIND(VIRGL_OBJECT_VERTEX_ELEMENTS), elements,
		VIRGL_CREATE(VIRGL_OBJECT_SURFACE, 5), surface, target, VIRGL_FORMAT_B8G8R8A8_UNORM, 0, 0,
		VIRGL_CMD(VIRGL_CCMD_SET_FRAMEBUFFER, 0, 3), 1, 0, surface,
		VIRGL_CREATE(VIRGL_OBJECT_SAMPLER_STATE, 9), sampler, 2U | (2U << 3) | (2U << 6) | (2U << 11), 0, 0, 0, 0, 0, 0, 0,
		VIRGL_CREATE(VIRGL_OBJECT_SAMPLER_VIEW, 6), view, texture, VIRGL_FORMAT_B8G8R8A8_UNORM, 0, 0, (1U << 3) | (2U << 6) | (3U << 9),
		VIRGL_CMD(VIRGL_CCMD_SET_SAMPLER_VIEWS, 0, 3), fragment_stage, 0, view,
		VIRGL_CMD(VIRGL_CCMD_BIND_SAMPLER_STATES, 0, 3), fragment_stage, 0, sampler,
	};
	const uint32_t bind[] = {
		VIRGL_CMD(VIRGL_CCMD_BIND_SHADER, 0, 2), vs, vertex_stage,
		VIRGL_CMD(VIRGL_CCMD_BIND_SHADER, 0, 2), fs, fragment_stage,
	};
	return virgl_submit_words(queue, setup, sizeof(setup) / sizeof(*setup)) &&
	       virgl_test_shader(queue, vs, vertex_stage, vs_text, sizeof(vs_text)) &&
	       virgl_test_shader(queue, fs, fragment_stage, fs_text, sizeof(fs_text)) &&
	       virgl_submit_words(queue, bind, sizeof(bind) / sizeof(*bind));
}

/* Viewport coordinates are small integers, so encode their exact IEEE 754 words. */
static uint32_t
virgl_float_word(int value)
{
	if (value == 0) {
		return 0;
	}
	uint32_t magnitude = value < 0 ? (uint32_t)-value : (uint32_t)value;
	unsigned exponent = 31U - __builtin_clz(magnitude);
	return (value < 0 ? 1U << 31 : 0) | ((127 + exponent) << 23) |
	       ((magnitude << (23 - exponent)) & 0x7fffff);
}

static boolean_t
virgl_alpha_draw(const struct virtio_gpu_queue *queue, uint32_t view, int x, int y,
    int width, int height, int target_height)
{
	const uint32_t half = 0x3f000000;
	/* VirGL's OpenGL viewport uses a bottom-left origin, while SkyLight damage
	 * and Y_0_TOP textures use top-left guest coordinates. The negative Y
	 * scale reverses vertex interpolation to keep the sprite upright. */
	const uint32_t draw[] = {
		VIRGL_CMD(VIRGL_CCMD_SET_SAMPLER_VIEWS, 0, 3), 1 /* fragment */, 0, view,
		VIRGL_CMD(VIRGL_CCMD_SET_VIEWPORT, 0, 7), 0, virgl_float_word(width), virgl_float_word(-height), half,
		virgl_float_word(x + width / 2), virgl_float_word(target_height - y - height / 2), half,
		VIRGL_CMD(VIRGL_CCMD_DRAW_VBO, 0, 12), 0, 4, 5 /* triangle strip */, 0, 1, 0, 0, 0, 0, 0, 3, 0,
	};
	return virgl_submit_words(queue, draw, sizeof(draw) / sizeof(*draw));
}

static boolean_t
virgl_test_compare(const uint32_t *bottom, const uint32_t *top, const uint32_t *output, boolean_t blend)
{
	unsigned max_error = 0;
	for (unsigned y = 0; y < VIRGL_TEST_EDGE; y++) {
		for (unsigned x = 0; x < VIRGL_TEST_EDGE; x++) {
			const unsigned start = VIRGL_TEST_OVERLAY_START, end = start + VIRGL_TEST_OVERLAY_SIZE;
			unsigned i = y * VIRGL_TEST_EDGE + x;
			uint32_t expected = bottom[i];
			unsigned alpha = 255;
			if (start <= x && x < end && start <= y && y < end) {
				uint32_t source = top[(y - start) * VIRGL_TEST_EDGE + x - start];
				if (blend) {
					alpha = source >> 24;
					expected = 0xff000000;
					for (unsigned shift = 0; shift < 24; shift += 8) {
						unsigned dst = (bottom[i] >> shift) & 255;
						unsigned src = (source >> shift) & 255;
						expected |= ((dst * (255 - alpha) + src * alpha + 127) / 255) << shift;
					}
				} else {
					expected = source;
				}
			}
			for (unsigned shift = 0; shift < 32; shift += 8) {
				int delta = (int)((output[i] >> shift) & 255) - (int)((expected >> shift) & 255);
				unsigned error = delta < 0 ? -delta : delta;
				unsigned tolerance = blend && alpha != 0 && alpha != 255 && shift < 24 ? 1 : 0;
				if (error > tolerance) {
					kprintf("IOAccelerator: VirGL %s mismatch at (%u,%u): got %08x expected %08x\n",
					    blend ? "alpha draw" : "BLIT", x, y, output[i], expected);
					return FALSE;
				}
				if (error > max_error) {
					max_error = error;
				}
			}
		}
	}
	if (blend) {
		kprintf("IOAccelerator: VirGL alpha draw matches %u CPU reference pixels (max channel error %u)\n",
		    VIRGL_TEST_EDGE * VIRGL_TEST_EDGE, max_error);
	} else {
		kprintf("IOAccelerator: VirGL composite matches all %u CPU reference pixels\n",
		    VIRGL_TEST_EDGE * VIRGL_TEST_EDGE);
	}
	return TRUE;
}

static boolean_t
virgl_test_composite(const struct virtio_gpu_queue *queue, unsigned scanout, vm_offset_t pixels)
{
	uint32_t *bottom = (uint32_t *)pixels;
	uint32_t *top = (uint32_t *)(pixels + PAGE_SIZE);
	uint32_t *output = (uint32_t *)(pixels + 2 * PAGE_SIZE);
	uint32_t *alpha_top = (uint32_t *)(pixels + 3 * PAGE_SIZE);
	uint32_t *alpha_output = (uint32_t *)(pixels + 4 * PAGE_SIZE);
	for (uint32_t y = 0; y < VIRGL_TEST_EDGE; y++) {
		for (uint32_t x = 0; x < VIRGL_TEST_EDGE; x++) {
			unsigned i = y * VIRGL_TEST_EDGE + x;
			bottom[i] = 0xff000030 | (x * 7 << 16) | (y * 7 << 8);
			top[i] = 0xff300000 | (y * 7 << 8) | x * 7;
			output[i] = 0;
			unsigned alpha = x < 5 ? 0 : (x < 11 ? 128 : 255);
			alpha_top[i] = (top[i] & 0x00ffffff) | (alpha << 24);
			alpha_output[i] = 0;
		}
	}
	struct virtio_gpu_ctx_create context = {
		.header = { .type = VIRTIO_GPU_CMD_CTX_CREATE, .ctx_id = VIRGL_TEST_CTX },
		.name_length = 8, .name = "SkyLight",
	};
	if (!virtio_gpu_request(queue, &context, sizeof(context), VIRTIO_GPU_RESP_OK_NODATA, sizeof(context.header)) ||
	    !virgl_test_resource(queue, VIRGL_TEST_BOTTOM, pixels) ||
	    !virgl_test_resource(queue, VIRGL_TEST_TOP, pixels + PAGE_SIZE) ||
	    !virgl_test_resource(queue, VIRGL_TEST_OUTPUT, pixels + 2 * PAGE_SIZE) ||
	    !virgl_test_transfer(queue, VIRGL_TEST_BOTTOM, VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D) ||
	    !virgl_test_transfer(queue, VIRGL_TEST_TOP, VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D)) {
		return FALSE;
	}

	/* Copy the first texture, then place an opaque rectangle from the second over it. */
	const uint32_t overlay_start = VIRGL_TEST_OVERLAY_START, overlay_size = VIRGL_TEST_OVERLAY_SIZE;
	struct virtio_gpu_submit_blits submit = {
		.header = { .type = VIRTIO_GPU_CMD_SUBMIT_3D, .ctx_id = VIRGL_TEST_CTX },
		.size = sizeof(submit.blits),
		.blits = {
			{
				.command = VIRGL_CCMD_BLIT | (VIRGL_BLIT_WORDS << 16), .flags = VIRGL_BLIT_RGBA | VIRGL_BLIT_LINEAR,
				.dst = { VIRGL_TEST_OUTPUT, 0, VIRGL_FORMAT_B8G8R8A8_UNORM,
					{ 0, 0, 0, VIRGL_TEST_EDGE, VIRGL_TEST_EDGE, 1 } },
				.src = { VIRGL_TEST_BOTTOM, 0, VIRGL_FORMAT_B8G8R8A8_UNORM,
					{ 0, 0, 0, VIRGL_TEST_EDGE, VIRGL_TEST_EDGE, 1 } },
			}, {
				.command = VIRGL_CCMD_BLIT | (VIRGL_BLIT_WORDS << 16), .flags = VIRGL_BLIT_RGBA | VIRGL_BLIT_LINEAR,
				.dst = { VIRGL_TEST_OUTPUT, 0, VIRGL_FORMAT_B8G8R8A8_UNORM,
					{ overlay_start, overlay_start, 0, overlay_size, overlay_size, 1 } },
				.src = { VIRGL_TEST_TOP, 0, VIRGL_FORMAT_B8G8R8A8_UNORM,
					{ 0, 0, 0, overlay_size, overlay_size, 1 } },
			},
		},
	};
	if (!virtio_gpu_request(queue, &submit, sizeof(submit), VIRTIO_GPU_RESP_OK_NODATA, sizeof(submit.header)) ||
	    !virgl_test_transfer(queue, VIRGL_TEST_OUTPUT, VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D) ||
	    !virgl_test_compare(bottom, top, output, FALSE)) {
		return FALSE;
	}

	/* Use a separate target and a striped overlay for the source-over test. */
	submit.blits[0].dst.resource = VIRGL_TEST_ALPHA_OUTPUT;
	submit.size = sizeof(submit.blits[0]);
	uint32_t submit_size = sizeof(submit) - sizeof(submit.blits[1]);
	if (!virgl_test_resource(queue, VIRGL_TEST_ALPHA_TOP, (vm_offset_t)alpha_top) ||
	    !virgl_test_resource(queue, VIRGL_TEST_ALPHA_OUTPUT, (vm_offset_t)alpha_output) ||
	    !virgl_test_transfer(queue, VIRGL_TEST_ALPHA_TOP, VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D) ||
	    !virtio_gpu_request(queue, &submit, submit_size, VIRTIO_GPU_RESP_OK_NODATA, sizeof(submit.header)) ||
	    !virgl_alpha_setup(queue, VIRGL_TEST_ALPHA_OUTPUT, VIRGL_TEST_ALPHA_TOP) ||
	    !virgl_alpha_draw(queue, VIRGL_CURSOR_VIEW, VIRGL_TEST_OVERLAY_START, VIRGL_TEST_OVERLAY_START,
	    VIRGL_TEST_OVERLAY_SIZE, VIRGL_TEST_OVERLAY_SIZE, VIRGL_TEST_EDGE) ||
	    !virgl_test_transfer(queue, VIRGL_TEST_ALPHA_OUTPUT, VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D) ||
	    !virgl_test_compare(bottom, alpha_top, alpha_output, TRUE)) {
		return FALSE;
	}
	kprintf("IOAccelerator: VirGL readback GPA=0x%llx bytes=%zu\n", kvtophys((vm_offset_t)alpha_output), VIRGL_TEST_BYTES);

	struct virtio_gpu_rect rect = { .width = VIRGL_TEST_EDGE, .height = VIRGL_TEST_EDGE };
	struct virtio_gpu_set_scanout set = {
		.header.type = VIRTIO_GPU_CMD_SET_SCANOUT,
		.rect = rect, .scanout = scanout, .resource = VIRGL_TEST_ALPHA_OUTPUT,
	};
	struct virtio_gpu_flush flush = {
		.header.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH,
		.rect = rect, .resource = VIRGL_TEST_ALPHA_OUTPUT,
	};
	return virtio_gpu_request(queue, &set, sizeof(set), VIRTIO_GPU_RESP_OK_NODATA, sizeof(set.header)) &&
	       virtio_gpu_request(queue, &flush, sizeof(flush), VIRTIO_GPU_RESP_OK_NODATA, sizeof(flush.header));
}

static boolean_t
virgl_live_init(const struct virtio_gpu_queue *queue, unsigned scanout,
    volatile struct virtio_pci_common_cfg *common)
{
	struct vc_fb_geometry fb;
	if (vc_fb_geometry(&fb) != 0 || !fb.width || !fb.height ||
	    fb.width > 4096 || fb.height > 2160 || fb.depth != 32) {
		return FALSE;
	}
	g_virgl_fb.width = fb.width;
	g_virgl_fb.height = fb.height;
	int readback = 0, direct = 0, fail_after = 0;
	PE_parse_boot_argn("virgl_readback", &readback, sizeof(readback));
	PE_parse_boot_argn("virgl_direct", &direct, sizeof(direct));
	g_virgl_fb.readback = readback != 0;
	g_virgl_fb.direct_enabled = direct == 1;
	if (direct == 1 && PE_parse_boot_argn("virgl_direct_test_fail_after", &fail_after, sizeof(fail_after)) && fail_after > 0) {
		g_virgl_fb.direct_test_fail_after = (unsigned)fail_after;
	}
	vm_size_t surface_bytes = round_page((vm_size_t)fb.width * fb.height * sizeof(uint32_t));
	vm_size_t cursor_bytes = round_page(VIRGL_CURSOR_TEXTURE_EDGE * VIRGL_CURSOR_TEXTURE_EDGE * sizeof(uint32_t));
	if (kmem_alloc_contig(kernel_map, &g_virgl_fb.base, surface_bytes, 0, 0, 0, 0,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    kmem_alloc_contig(kernel_map, &g_virgl_fb.cursor, cursor_bytes, 0, 0, 0, 0,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    (readback && kmem_alloc_contig(kernel_map, &g_virgl_fb.output, surface_bytes, 0, 0, 0, 0,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS)) {
		return FALSE;
	}

	struct virtio_gpu_ctx_create context = {
		.header = { .type = VIRTIO_GPU_CMD_CTX_CREATE, .ctx_id = VIRGL_TEST_CTX },
		.name_length = 8, .name = "SkyLight",
	};
	struct virtio_gpu_set_scanout set = {
		.header.type = VIRTIO_GPU_CMD_SET_SCANOUT,
		.rect = { .width = fb.width, .height = fb.height }, .scanout = scanout,
		.resource = VIRGL_LIVE_OUTPUT,
	};
	if (!virtio_gpu_request(queue, &context, sizeof(context), VIRTIO_GPU_RESP_OK_NODATA, sizeof(context.header)) ||
	    !virgl_create_resource(queue, VIRGL_LIVE_BASE, g_virgl_fb.base, fb.width, fb.height) ||
	    !virgl_create_resource(queue, VIRGL_LIVE_CURSOR, g_virgl_fb.cursor,
	    VIRGL_CURSOR_TEXTURE_EDGE, VIRGL_CURSOR_TEXTURE_EDGE) ||
	    !virgl_create_resource(queue, VIRGL_LIVE_OUTPUT, g_virgl_fb.output, fb.width, fb.height) ||
	    !virgl_alpha_setup(queue, VIRGL_LIVE_OUTPUT, VIRGL_LIVE_CURSOR) ||
	    !virtio_gpu_request(queue, &set, sizeof(set), VIRTIO_GPU_RESP_OK_NODATA, sizeof(set.header))) {
		return FALSE;
	}
	g_virgl_fb.queue = *queue;
	g_virgl_fb.common = common;
	kprintf("IOAccelerator: SkyLight VirGL cursor scanout %u ready (%ux%u)\n", scanout, fb.width, fb.height);
	return TRUE;
}

void
io_accelerator_init(void)
{
	uint8_t bus = 0, slot = 0;
	boolean_t found = FALSE;

	vi_init(); /* Input works even when no VirtIO GPU is present. */
	kprintf("IOAccelerator: probing PCI for VirtIO-GPU\n");
	for (uint8_t b = 0; b < 4 && !found; b++) {
		for (uint8_t s = 0; s < 32; s++) {
			uint32_t id = pci_read32(b, s, 0, 0);
			if (id == ((uint32_t)VIRTIO_PCI_DEVICE_GPU << 16 | VIRTIO_PCI_VENDOR)) {
				bus = b;
				slot = s;
				found = TRUE;
				break;
			}
		}
	}
	if (!found) {
		kprintf("IOAccelerator: VirtIO-GPU device not found on PCI bus\n");
		return;
	}

	g_ioaccel.pci_vendor = VIRTIO_PCI_VENDOR;
	g_ioaccel.pci_device = VIRTIO_PCI_DEVICE_GPU;
	kprintf("IOAccelerator: found VirtIO-GPU at PCI [%02x:%02x.0]\n", bus, slot);
	uint32_t command = pci_read32(bus, slot, 0, 0x04) & 0xffff;
	pci_write32(bus, slot, 0, 0x04, command | 0x06); /* Memory space and bus master. */

	uint64_t common_phys = 0, notify_phys = 0;
	uint32_t notify_length = 0, notify_multiplier = 0;
	uint8_t cap = pci_read32(bus, slot, 0, 0x34) & 0xff;
	for (unsigned remaining = 48; cap >= 0x40 && !(cap & 3) && remaining; remaining--) {
		uint32_t header = pci_read32(bus, slot, 0, cap);
		uint8_t next = (header >> 8) & 0xff;
		unsigned size = (header >> 16) & 0xff;
		unsigned kind = header >> 24;
		if ((header & 0xff) == 0x09 && size >= 16 && cap + size <= 256 &&
		    (kind == VIRTIO_PCI_CAP_COMMON_CFG || kind == VIRTIO_PCI_CAP_NOTIFY_CFG)) {
			unsigned bar = pci_read32(bus, slot, 0, cap + 4) & 0xff;
			uint32_t offset = pci_read32(bus, slot, 0, cap + 8);
			uint32_t length = pci_read32(bus, slot, 0, cap + 12);
			uint64_t base = virtio_pci_read_bar(bus, slot, 0, bar);
			if (base && base <= UINT64_MAX - offset - length) {
				if (kind == VIRTIO_PCI_CAP_COMMON_CFG && !common_phys &&
				    length >= sizeof(struct virtio_pci_common_cfg) && !(offset & 3)) {
					common_phys = base + offset;
					kprintf("IOAccelerator: common config at BAR%u+0x%x\n", bar, offset);
				} else if (kind == VIRTIO_PCI_CAP_NOTIFY_CFG && !notify_phys &&
				    size >= 20 && length >= sizeof(uint16_t) && !(offset & 1)) {
					notify_phys = base + offset;
					notify_length = length;
					notify_multiplier = pci_read32(bus, slot, 0, cap + 16);
					kprintf("IOAccelerator: notifications at BAR%u+0x%x\n", bar, offset);
				}
			}
		}
		cap = next;
	}
	if (!common_phys || !notify_phys) {
		kprintf("IOAccelerator: required PCI capabilities missing\n");
		return;
	}

	vm_offset_t common_map = io_map_spec(trunc_page(common_phys),
	    round_page((common_phys & PAGE_MASK) + sizeof(struct virtio_pci_common_cfg)), VM_WIMG_IO);
	if (!common_map) {
		kprintf("IOAccelerator: cannot map common config\n");
		return;
	}
	volatile struct virtio_pci_common_cfg *common =
	    (volatile struct virtio_pci_common_cfg *)(common_map + (common_phys & PAGE_MASK));
	if (!virtio_gpu_reset(common)) {
		kprintf("IOAccelerator: device reset timed out\n");
		return;
	}

	vm_offset_t page = 0, pixels = 0;
	vm_size_t pixel_bytes = 0;
	int virgl_test = 0, virgl_skylight = 0;
	PE_parse_boot_argn("virgl_test", &virgl_test, sizeof(virgl_test));
	PE_parse_boot_argn("virgl_skylight", &virgl_skylight, sizeof(virgl_skylight));
	boolean_t virgl = virgl_test || virgl_skylight;
	const char *error = "device does not offer Virtio 1.0";
	common->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
	common->device_status |= VIRTIO_STATUS_DRIVER;
	common->device_feature_select = 1;
	uint32_t features_hi = common->device_feature;
	if (!(features_hi & VIRTIO_F_VERSION_1_HI)) {
		goto fail;
	}
	common->device_feature_select = 0;
	if (virgl && !(common->device_feature & VIRTIO_GPU_F_VIRGL)) {
		error = "device does not offer VirGL";
		goto fail;
	}
	/* Keep features limited to the transport and the optional VirGL test. */
	common->driver_feature_select = 0;
	common->driver_feature = virgl ? VIRTIO_GPU_F_VIRGL : 0;
	common->driver_feature_select = 1;
	common->driver_feature = VIRTIO_F_VERSION_1_HI;
	common->device_status |= VIRTIO_STATUS_FEATURES_OK;
	if (!(common->device_status & VIRTIO_STATUS_FEATURES_OK)) {
		error = "device rejected features";
		goto fail;
	}

	common->queue_select = 0;
	uint16_t size = common->queue_size;
	if (common->num_queues == 0 || size < 2 || (size & (size - 1)) || common->queue_enable) {
		error = "invalid control queue";
		goto fail;
	}
	if (size > 64) {
		size = 64;
	}
	uint64_t notify_offset = (uint64_t)common->queue_notify_off * notify_multiplier;
	if ((notify_offset & 1) || notify_offset > notify_length - sizeof(uint16_t)) {
		error = "queue notification outside its capability";
		goto fail;
	}
	uint64_t doorbell = notify_phys + notify_offset;
	vm_offset_t notify_map = io_map_spec(trunc_page(doorbell), PAGE_SIZE, VM_WIMG_IO);
	if (!notify_map) {
		error = "cannot map queue notification";
		goto fail;
	}
	volatile uint16_t *notify = (volatile uint16_t *)(notify_map + (doorbell & PAGE_MASK));

	if (kmem_alloc_contig(kernel_map, &page, PAGE_SIZE, 0, 0, 0, 0,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		error = "cannot allocate control queue";
		goto fail;
	}
	bzero((void *)page, PAGE_SIZE);
	struct virtio_gpu_queue queue = { .page = page, .phys = kvtophys(page), .size = size, .notify = notify };
	struct vring_avail *avail = (struct vring_avail *)(page + VIRTIO_GPU_AVAIL_OFFSET);
	avail->flags = VRING_AVAIL_F_NO_INTERRUPT;
	uint64_t desc_phys = queue.phys + VIRTIO_GPU_DESC_OFFSET;
	uint64_t avail_phys = queue.phys + VIRTIO_GPU_AVAIL_OFFSET;
	uint64_t used_phys = queue.phys + VIRTIO_GPU_USED_OFFSET;
	common->queue_size = size;
	common->queue_desc_lo = (uint32_t)desc_phys;
	common->queue_desc_hi = (uint32_t)(desc_phys >> 32);
	common->queue_avail_lo = (uint32_t)avail_phys;
	common->queue_avail_hi = (uint32_t)(avail_phys >> 32);
	common->queue_used_lo = (uint32_t)used_phys;
	common->queue_used_hi = (uint32_t)(used_phys >> 32);
	__sync_synchronize();
	common->queue_enable = 1;
	common->device_status |= VIRTIO_STATUS_DRIVER_OK;

	struct virtio_gpu_ctrl_hdr display_request = { .type = VIRTIO_GPU_CMD_GET_DISPLAY_INFO };
	struct virtio_gpu_display_info *reply = (struct virtio_gpu_display_info *)(page + VIRTIO_GPU_REPLY_OFFSET);
	if (!virtio_gpu_request(&queue, &display_request, sizeof(display_request),
	    VIRTIO_GPU_RESP_OK_DISPLAY_INFO, sizeof(*reply))) {
		error = "GET_DISPLAY_INFO did not complete successfully";
		goto fail;
	}

	unsigned scanout = VIRTIO_GPU_MAX_SCANOUTS;
	for (unsigned i = 0; i < VIRTIO_GPU_MAX_SCANOUTS; i++) {
		if (reply->scanout[i].enabled) {
			kprintf("IOAccelerator: scanout %u %ux%u\n", i,
			    reply->scanout[i].rect.width, reply->scanout[i].rect.height);
			if (scanout == VIRTIO_GPU_MAX_SCANOUTS) {
				scanout = i;
			}
		}
	}
	g_ioaccel.num_queues = common->num_queues;
	g_ioaccel.queue_size = size;
	if (virgl_test) {
		if (scanout == VIRTIO_GPU_MAX_SCANOUTS) {
			error = "no enabled scanout for VirGL test";
			goto fail;
		}
		pixel_bytes = VIRGL_TEST_PAGES * PAGE_SIZE;
		if (kmem_alloc_contig(kernel_map, &pixels, pixel_bytes, 0, 0, 0, 0,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			error = "cannot allocate VirGL test textures";
			goto fail;
		}
		if (!virgl_test_composite(&queue, scanout, pixels)) {
			error = "VirGL composite test did not complete successfully";
			goto fail;
		}
		kprintf("IOAccelerator: VirGL composite on scanout %u (%ux%u)\n",
		    scanout, VIRGL_TEST_EDGE, VIRGL_TEST_EDGE);
		return;
	}
	if (virgl_skylight) {
		if (scanout == VIRTIO_GPU_MAX_SCANOUTS || !virgl_live_init(&queue, scanout, common)) {
			error = "cannot initialize SkyLight VirGL scanout";
			goto fail;
		}
		return;
	}
	int show_pattern = 0, mirror_skylight = 0;
	PE_parse_boot_argn("virtio_scanout", &show_pattern, sizeof(show_pattern));
	PE_parse_boot_argn("virtio_skylight", &mirror_skylight, sizeof(mirror_skylight));
	if (show_pattern || mirror_skylight) {
		if (scanout == VIRTIO_GPU_MAX_SCANOUTS) {
			error = "no enabled VirtIO scanout";
			goto fail;
		}
		struct virtio_gpu_rect rect = { .width = VIRTIO_GPU_TEST_WIDTH, .height = VIRTIO_GPU_TEST_HEIGHT };
		if (mirror_skylight) {
			struct vc_fb_geometry fb;
			if (vc_fb_geometry(&fb) != 0 || !fb.width || !fb.height ||
			    fb.width > 4096 || fb.height > 2160 || fb.depth != 32) {
				error = "unsupported GOP geometry for SkyLight scanout";
				goto fail;
			}
			rect.width = fb.width;
			rect.height = fb.height;
		}
		uint32_t pitch = rect.width * sizeof(uint32_t);
		pixel_bytes = round_page((vm_size_t)pitch * rect.height);
		if (kmem_alloc_contig(kernel_map, &pixels, pixel_bytes, 0, 0, 0, 0,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			error = "cannot allocate scanout backing";
			goto fail;
		}
		if (mirror_skylight) {
			bzero((void *)pixels, pixel_bytes);
		} else {
			virtio_gpu_fill_test_pattern(pixels);
		}
		if (!virtio_gpu_create_scanout(&queue, scanout, pixels, rect.width, rect.height)) {
			error = "cannot configure scanout resource";
			goto fail;
		}
		/* The scanout and its DMA storage are owned by this device until reboot. */
		if (mirror_skylight) {
			g_virtio_fb.queue = queue;
			g_virtio_fb.common = common;
			g_virtio_fb.pixels = pixels;
			g_virtio_fb.width = rect.width;
			g_virtio_fb.height = rect.height;
			kprintf("IOAccelerator: SkyLight VirtIO scanout %u ready (%ux%u)\n", scanout, rect.width, rect.height);
		} else {
			if (!virtio_gpu_update(&queue, rect, pitch)) {
				error = "test scanout did not complete successfully";
				goto fail;
			}
			kprintf("IOAccelerator: VirtIO test pattern on scanout %u (%ux%u)\n", scanout, rect.width, rect.height);
		}
		return;
	}

	if (virtio_gpu_reset(common)) {
		kmem_free(kernel_map, page, PAGE_SIZE);
	} else {
		kprintf("IOAccelerator: device reset after GET_DISPLAY_INFO timed out\n");
	}
	return;

fail:
	kprintf("IOAccelerator: %s\n", error);
	common->device_status |= VIRTIO_STATUS_FAILED;
	if (virtio_gpu_reset(common)) {
		vm_size_t surface_bytes = round_page((vm_size_t)g_virgl_fb.width * g_virgl_fb.height * sizeof(uint32_t));
		if (g_virgl_fb.base) kmem_free(kernel_map, g_virgl_fb.base, surface_bytes);
		if (g_virgl_fb.output) kmem_free(kernel_map, g_virgl_fb.output, surface_bytes);
		if (g_virgl_fb.cursor) kmem_free(kernel_map, g_virgl_fb.cursor,
		    round_page(VIRGL_CURSOR_TEXTURE_EDGE * VIRGL_CURSOR_TEXTURE_EDGE * sizeof(uint32_t)));
		if (pixels) {
			kmem_free(kernel_map, pixels, pixel_bytes);
		}
		if (page) {
			kmem_free(kernel_map, page, PAGE_SIZE);
		}
	}
}

static int
virtio_gpu_present(struct proc *p, user_addr_t src)
{
	if (proc_pid(p) != 1) {
		return EPERM;
	}
	if (!g_virtio_fb.pixels) {
		return ENODEV;
	}

	struct darwinos_fb_region region;
	int error = copyin(src, &region, sizeof(region));
	if (error) {
		return error;
	}
	uint32_t width = g_virtio_fb.width, height = g_virtio_fb.height;
	uint32_t pitch = width * sizeof(uint32_t);
	if (!region.framebuffer || region.framebuffer > UINT64_MAX - (uint64_t)pitch * height ||
	    region.surface_width != width || region.surface_height != height ||
	    !region.width || !region.height || region.x >= width || region.y >= height ||
	    region.width > width - region.x || region.height > height - region.y) {
		return EINVAL;
	}
	if (__atomic_exchange_n(&g_virtio_fb.busy, 1, __ATOMIC_ACQUIRE)) {
		return EBUSY;
	}
	if (g_virtio_fb.failed) {
		error = EIO;
		goto done;
	}

	size_t offset = (size_t)region.y * pitch + region.x * sizeof(uint32_t);
	if (region.width == width) {
		error = copyin(region.framebuffer + offset, (void *)(g_virtio_fb.pixels + offset),
		    (size_t)region.height * pitch);
	} else {
		for (uint32_t row = 0; row < region.height && !error; row++, offset += pitch) {
			error = copyin(region.framebuffer + offset, (void *)(g_virtio_fb.pixels + offset),
			    region.width * sizeof(uint32_t));
		}
	}
	if (!error) {
		struct virtio_gpu_rect rect = { region.x, region.y, region.width, region.height };
		if (!virtio_gpu_update(&g_virtio_fb.queue, rect, pitch)) {
			g_virtio_fb.failed = TRUE;
			/* Stop submitting to a timed-out queue. Its DMA pages stay reserved. */
			virtio_gpu_reset(g_virtio_fb.common);
			kprintf("IOAccelerator: SkyLight scanout disabled after failed update\n");
			error = EIO;
		} else if (++g_virtio_fb.updates <= 8) {
			kprintf("IOAccelerator: SkyLight update %u: x=%u y=%u %ux%u\n",
			    g_virtio_fb.updates, region.x, region.y, region.width, region.height);
		}
	}

done:
	__atomic_store_n(&g_virtio_fb.busy, 0, __ATOMIC_RELEASE);
	return error;
}

static void
virgl_cursor_damage(struct virtio_gpu_rect *rect, int32_t x, int32_t y, uint32_t width, uint32_t height)
{
	uint32_t right = MAX(rect->x + rect->width, MIN((int32_t)width, x + DARWINOS_FB_CURSOR_EDGE));
	uint32_t bottom = MAX(rect->y + rect->height, MIN((int32_t)height, y + DARWINOS_FB_CURSOR_EDGE));
	rect->x = MIN(rect->x, (uint32_t)MAX(x, 0));
	rect->y = MIN(rect->y, (uint32_t)MAX(y, 0));
	rect->width = right - rect->x;
	rect->height = bottom - rect->y;
}

/* These rectangles are already clipped to the framebuffer. */
static void
virgl_union_damage(struct virtio_gpu_rect *a, struct virtio_gpu_rect b)
{
	uint32_t right = MAX(a->x + a->width, b.x + b.width);
	uint32_t bottom = MAX(a->y + a->height, b.y + b.height);
	a->x = MIN(a->x, b.x);
	a->y = MIN(a->y, b.y);
	a->width = right - a->x;
	a->height = bottom - a->y;
}

static boolean_t
virgl_damage_intersects(struct virtio_gpu_rect a, struct virtio_gpu_rect b)
{
	return a.x < b.x + b.width && b.x < a.x + a.width &&
	       a.y < b.y + b.height && b.y < a.y + a.height;
}

static boolean_t
virgl_window_buffer(uint64_t ptr, uint32_t stride, uint32_t width, uint32_t height)
{
	uint64_t row = (uint64_t)width * sizeof(uint32_t);
	uint64_t span = (uint64_t)(height - 1) * stride + row;
	return ptr && !(stride & (sizeof(uint32_t) - 1)) && stride >= row && ptr <= UINT64_MAX - span;
}

/* Lazy allocation: selector 7 and selector 8 with no window pay no extra DMA memory.
 * The shader samples only the upper-left logical quadrant. Initialize it explicitly;
 * never rely on uninitialized host texture memory for transparent padding. */
static int
virgl_window_init(const struct virtio_gpu_queue *queue)
{
	if (g_virgl_fb.window_ready) return 0;
	if (kmem_alloc_contig(kernel_map, &g_virgl_fb.window, round_page(VIRGL_WINDOW_BYTES), 0, 0, 0, 0,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) return ENOMEM;
	bzero((void *)g_virgl_fb.window, VIRGL_WINDOW_BYTES);
	const uint32_t view[] = {
		VIRGL_CREATE(VIRGL_OBJECT_SAMPLER_VIEW, 6), VIRGL_WINDOW_VIEW, VIRGL_LIVE_WINDOW,
		VIRGL_FORMAT_B8G8R8A8_UNORM, 0, 0, (1U << 3) | (2U << 6) | (3U << 9),
	};
	struct virtio_gpu_rect logical = { .width = DARWINOS_FB_WINDOW_MAX_W, .height = DARWINOS_FB_WINDOW_MAX_H };
	if (!virgl_create_resource(queue, VIRGL_LIVE_WINDOW, g_virgl_fb.window,
	        VIRGL_WINDOW_TEXTURE_W, VIRGL_WINDOW_TEXTURE_H) ||
	    !virgl_submit_words(queue, view, sizeof(view) / sizeof(*view)) ||
	    !virgl_transfer(queue, VIRGL_LIVE_WINDOW, VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D,
	        logical, VIRGL_WINDOW_TEXTURE_W, VIRGL_WINDOW_TEXTURE_H)) return EIO;
	g_virgl_fb.window_ready = TRUE;
	return 0;
}

static int
virgl_live_present(struct proc *p, user_addr_t src, unsigned selector)
{
	if (proc_pid(p) != 1) {
		return EPERM;
	}
	boolean_t direct = selector == DARWINOS_FB_VIRGL_DIRECT_PRESENT;
	if (!g_virgl_fb.common || (direct && !__atomic_load_n(&g_virgl_fb.direct_enabled, __ATOMIC_ACQUIRE))) {
		return ENODEV;
	}
	struct darwinos_fb_direct_layers packet = {};
	const struct darwinos_fb_window_layers *v2 = &packet.window_frame;
	size_t bytes = direct ? sizeof(packet) : selector == DARWINOS_FB_VIRGL_WINDOW_PRESENT ?
	    sizeof(*v2) : sizeof(v2->cursor_frame);
	int error = copyin(src, &packet, bytes);
	if (error) {
		return error;
	}
	if (packet.reserved || (packet.flags & ~DARWINOS_FB_DIRECT_BASE_UNCHANGED)) return EINVAL;
	const struct darwinos_fb_layers *layers = &v2->cursor_frame;
	const struct darwinos_fb_region *frame = &layers->frame;
	uint32_t width = g_virgl_fb.width, height = g_virgl_fb.height;
	uint32_t pitch = width * sizeof(uint32_t);
	if (!frame->framebuffer || frame->framebuffer > UINT64_MAX - (uint64_t)pitch * height ||
	    frame->surface_width != width || frame->surface_height != height ||
	    !frame->width || !frame->height || frame->x >= width || frame->y >= height ||
	    frame->width > width - frame->x || frame->height > height - frame->y) {
		return EINVAL;
	}
	boolean_t cursor = layers->cursor != 0;
	int32_t cx = layers->cursor_x, cy = layers->cursor_y;
	uint32_t cw = layers->cursor_width, ch = layers->cursor_height;
	const size_t cursor_row = DARWINOS_FB_CURSOR_EDGE * sizeof(uint32_t);
	const size_t cursor_limit = DARWINOS_FB_CURSOR_EDGE * cursor_row;
	if (cursor && ((!direct && (!layers->underlay || layers->underlay > UINT64_MAX - cursor_limit)) ||
	    layers->cursor > UINT64_MAX - cursor_limit || !cw || cw > DARWINOS_FB_CURSOR_EDGE ||
	    !ch || ch > DARWINOS_FB_CURSOR_EDGE || cx <= -(int32_t)cw || cy <= -(int32_t)ch ||
	    cx >= (int32_t)width || cy >= (int32_t)height)) {
		return EINVAL;
	}
	boolean_t window = v2->window != 0;
	struct virtio_gpu_rect win = {};
	int32_t wx = v2->window_x, wy = v2->window_y;
	uint32_t ww = v2->window_width, wh = v2->window_height;
	if (window) {
		/* Reject off-screen or overflowing geometry before adding signed coordinates. */
		if (!ww || ww > DARWINOS_FB_WINDOW_MAX_W || !wh || wh > DARWINOS_FB_WINDOW_MAX_H ||
		    wx <= -(int32_t)ww || wy <= -(int32_t)wh || wx >= (int32_t)width || wy >= (int32_t)height ||
		    !virgl_window_buffer(v2->window, v2->window_stride, ww, wh) ||
		    (!direct && !virgl_window_buffer(v2->window_underlay, v2->window_underlay_stride, ww, wh))) return EINVAL;
		win.x = (uint32_t)MAX(wx, 0);
		win.y = (uint32_t)MAX(wy, 0);
		win.width = (uint32_t)MIN(wx + (int32_t)ww, (int32_t)width) - win.x;
		win.height = (uint32_t)MIN(wy + (int32_t)wh, (int32_t)height) - win.y;
	}
	if (__atomic_exchange_n(&g_virgl_fb.busy, 1, __ATOMIC_ACQUIRE)) {
		return EBUSY;
	}
	if (g_virgl_fb.failed) {
		error = EIO;
		goto done;
	}
	if (direct) {
		if (!__atomic_load_n(&g_virgl_fb.direct_enabled, __ATOMIC_ACQUIRE)) {
			error = ENODEV;
			goto done;
		}
		/* Explicit recovery test only: refuse before touching any device state.
		 * Leave last_direct set: the next mirror frame must replace the entire base. */
		if (g_virgl_fb.direct_test_fail_after && g_virgl_fb.direct_test_successes >= g_virgl_fb.direct_test_fail_after) {
			__atomic_store_n(&g_virgl_fb.direct_enabled, FALSE, __ATOMIC_RELEASE);
			kprintf("IOAccelerator: SkyLight VirGL GPU-first injected test failure\n");
			error = EIO;
			goto done;
		}
	}

	boolean_t upload_window = window && (!g_virgl_fb.last_window ||
	    v2->window_generation != g_virgl_fb.texture_generation || v2->window != g_virgl_fb.texture_src ||
	    ww != g_virgl_fb.texture_width || wh != g_virgl_fb.texture_height || v2->window_stride != g_virgl_fb.texture_stride);
	boolean_t moved = window && (wx != g_virgl_fb.last_window_x || wy != g_virgl_fb.last_window_y);
	/* Trust the clean-base hint only for a cursor update on the same successful
	 * direct scene. On entry, mode changes, or any observable scene change,
	 * take a complete base even if the caller submitted a tiny damage box. */
	boolean_t retain_base = direct && (packet.flags & DARWINOS_FB_DIRECT_BASE_UNCHANGED) &&
	    g_virgl_fb.frames && g_virgl_fb.last_direct && frame->framebuffer == g_virgl_fb.last_direct_base &&
	    window == g_virgl_fb.last_window && !moved && !upload_window;
	struct virtio_gpu_rect rect = { frame->x, frame->y, frame->width, frame->height };
	if (!g_virgl_fb.frames || direct != g_virgl_fb.last_direct || (direct && !retain_base)) {
		rect = (struct virtio_gpu_rect){ .width = width, .height = height };
	} else {
		if (g_virgl_fb.last_cursor) virgl_cursor_damage(&rect, g_virgl_fb.last_x, g_virgl_fb.last_y, width, height);
		if (cursor) virgl_cursor_damage(&rect, cx, cy, width, height);
	}
	if (g_virgl_fb.last_window && (!window || moved || upload_window))
		virgl_union_damage(&rect, g_virgl_fb.last_window_rect);
	boolean_t draw_window = window && (upload_window || moved || virgl_damage_intersects(rect, win));
	if (draw_window) virgl_union_damage(&rect, win); /* The full quad must never blend over its previous draw. */
	if (!retain_base) {
		size_t offset = (size_t)rect.y * pitch + rect.x * sizeof(uint32_t);
		if (rect.width == width) {
			error = copyin(frame->framebuffer + offset, (void *)(g_virgl_fb.base + offset), (size_t)rect.height * pitch);
		} else {
			for (uint32_t row = 0; row < rect.height && !error; row++, offset += pitch) {
				error = copyin(frame->framebuffer + offset, (void *)(g_virgl_fb.base + offset), rect.width * sizeof(uint32_t));
			}
		}
		if (error) goto done;
	}

	if (cursor && !direct) {
		int32_t left = MAX(cx, 0), top = MAX(cy, 0);
		int32_t right = MIN(cx + (int32_t)cw, (int32_t)width);
		int32_t bottom = MIN(cy + (int32_t)ch, (int32_t)height);
		for (int32_t y = top; y < bottom; y++) {
			error = copyin(layers->underlay + (y - top) * cursor_row,
			    (void *)(g_virgl_fb.base + (size_t)y * pitch + left * sizeof(uint32_t)),
			    (right - left) * sizeof(uint32_t));
			if (error) goto done;
		}

	}
	if (cursor) {
		uint32_t *sprite = (uint32_t *)g_virgl_fb.cursor;
		bzero(sprite, VIRGL_CURSOR_TEXTURE_EDGE * VIRGL_CURSOR_TEXTURE_EDGE * sizeof(*sprite));
		for (uint32_t y = 0; y < ch; y++) {
			uint32_t *row = sprite + y * VIRGL_CURSOR_TEXTURE_EDGE;
			error = copyin(layers->cursor + y * cw * sizeof(*row), row, cw * sizeof(*row));
			if (error) goto done;
			/* Match SkyLight's software fast path for alpha 254. */
			for (uint32_t x = 0; x < cw; x++) {
				if ((row[x] >> 24) == 254) row[x] |= 0xff000000;
			}
		}
	}

	/* Mirror frames include the CPU Terminal beneath the CPU cursor. Direct
	 * frames are clean bases; neither underlay is accessed in that mode. */
	const struct virtio_gpu_queue *queue = &g_virgl_fb.queue;
	struct virtio_gpu_rect upload = {};
	if (draw_window && !direct) {
		uint32_t local_x = (uint32_t)((int32_t)win.x - wx), local_y = (uint32_t)((int32_t)win.y - wy);
		for (uint32_t row = 0; row < win.height; row++) {
			error = copyin(v2->window_underlay + (uint64_t)(local_y + row) * v2->window_underlay_stride +
			        (size_t)local_x * sizeof(uint32_t),
			    (void *)(g_virgl_fb.base + (size_t)(win.y + row) * pitch + win.x * sizeof(uint32_t)),
			    win.width * sizeof(uint32_t));
			if (error) goto done;
		}
	}
	if (upload_window) {
		error = virgl_window_init(queue);
		if (error == EIO) goto failed;
		if (error) goto done;
		/* Only the previous and current logical rectangles can contain source pixels.
		 * Zero overlapping padding when shrinking; never upload the whole 2x atlas. */
		upload.width = MAX(ww, g_virgl_fb.texture_width);
		upload.height = MAX(wh, g_virgl_fb.texture_height);
		for (uint32_t row = 0; row < upload.height; row++) {
			uint32_t *dst = (uint32_t *)g_virgl_fb.window + (size_t)row * VIRGL_WINDOW_TEXTURE_W;
			uint32_t copied = 0;
			if (row < wh) {
				error = copyin(v2->window + (uint64_t)row * v2->window_stride, dst, ww * sizeof(*dst));
				if (error) goto done;
				copied = ww;
			}
			bzero(dst + copied, (upload.width - copied) * sizeof(*dst));
		}
	}
	const struct virgl_box box = { rect.x, rect.y, 0, rect.width, rect.height, 1 };
	const struct virgl_blit blit = {
		.command = VIRGL_CCMD_BLIT | (VIRGL_BLIT_WORDS << 16), .flags = VIRGL_BLIT_RGBA | VIRGL_BLIT_LINEAR,
		.dst = { VIRGL_LIVE_OUTPUT, 0, VIRGL_FORMAT_B8G8R8A8_UNORM, box },
		.src = { VIRGL_LIVE_BASE, 0, VIRGL_FORMAT_B8G8R8A8_UNORM, box },
	};
	uint32_t words[sizeof(blit) / sizeof(uint32_t)];
	bcopy(&blit, words, sizeof(blit));
	const struct virtio_gpu_rect sprite_rect = { .width = DARWINOS_FB_CURSOR_EDGE, .height = DARWINOS_FB_CURSOR_EDGE };
	struct virtio_gpu_flush flush = {
		.header.type = VIRTIO_GPU_CMD_RESOURCE_FLUSH,
		.rect = rect, .resource = VIRGL_LIVE_OUTPUT,
	};
	if ((upload_window && !virgl_transfer(queue, VIRGL_LIVE_WINDOW, VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D,
	        upload, VIRGL_WINDOW_TEXTURE_W, VIRGL_WINDOW_TEXTURE_H)) ||
	    (!retain_base && !virgl_transfer(queue, VIRGL_LIVE_BASE, VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D, rect, width, height)) ||
	    !virgl_submit_words(queue, words, sizeof(words) / sizeof(*words)) ||
	    (draw_window && !virgl_alpha_draw(queue, VIRGL_WINDOW_VIEW, wx, wy,
	        DARWINOS_FB_WINDOW_MAX_W, DARWINOS_FB_WINDOW_MAX_H, height)) ||
	    (cursor && (!virgl_transfer(queue, VIRGL_LIVE_CURSOR, VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D, sprite_rect,
	    VIRGL_CURSOR_TEXTURE_EDGE, VIRGL_CURSOR_TEXTURE_EDGE) || !virgl_alpha_draw(queue, VIRGL_CURSOR_VIEW, cx, cy,
	        DARWINOS_FB_CURSOR_EDGE, DARWINOS_FB_CURSOR_EDGE, height))) ||
	    !virtio_gpu_request(queue, &flush, sizeof(flush), VIRTIO_GPU_RESP_OK_NODATA, sizeof(flush.header))) {
		goto failed;
	}
	if (draw_window && !g_virgl_fb.window_reported) {
		kprintf("IOAccelerator: SkyLight VirGL Terminal layer active layer_rect=%u,%u %ux%u\n",
		    win.x, win.y, win.width, win.height);
		g_virgl_fb.window_reported = TRUE;
	}
	g_virgl_fb.last_window = window;
	if (window) {
		g_virgl_fb.last_window_rect = win;
		g_virgl_fb.last_window_x = wx;
		g_virgl_fb.last_window_y = wy;
	}
	if (upload_window) {
		g_virgl_fb.texture_generation = v2->window_generation;
		g_virgl_fb.texture_src = v2->window;
		g_virgl_fb.texture_stride = v2->window_stride;
		g_virgl_fb.texture_width = ww;
		g_virgl_fb.texture_height = wh;
	}
	g_virgl_fb.last_cursor = cursor;
	g_virgl_fb.last_x = cx;
	g_virgl_fb.last_y = cy;
	g_virgl_fb.frames++;
	if (g_virgl_fb.readback) {
		struct virtio_gpu_rect full = { .width = width, .height = height };
		if (!virgl_transfer(queue, VIRGL_LIVE_OUTPUT, VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D, full, width, height)) {
			goto failed;
		}
		if (window) {
			kprintf("IOAccelerator: SkyLight VirGL frame %u readback GPA=0x%llx bytes=%zu rect=%u,%u %ux%u window=terminal layer_rect=%u,%u %ux%u\n",
			    g_virgl_fb.frames, kvtophys(g_virgl_fb.output), (size_t)pitch * height, rect.x, rect.y,
			    rect.width, rect.height, win.x, win.y, win.width, win.height);
		} else {
			kprintf("IOAccelerator: SkyLight VirGL frame %u readback GPA=0x%llx bytes=%zu rect=%u,%u %ux%u window=none\n",
			    g_virgl_fb.frames, kvtophys(g_virgl_fb.output), (size_t)pitch * height,
			    rect.x, rect.y, rect.width, rect.height);
		}
	}
	if (direct && g_virgl_fb.direct_test_fail_after) g_virgl_fb.direct_test_successes++;
	g_virgl_fb.last_direct = direct;
	g_virgl_fb.last_direct_base = direct ? frame->framebuffer : 0;
	if (direct && !g_virgl_fb.direct_reported) {
		kprintf("IOAccelerator: SkyLight VirGL GPU-first frame ready\n");
		g_virgl_fb.direct_reported = TRUE;
	}
	if (retain_base && !g_virgl_fb.retained_reported) {
		kprintf("IOAccelerator: SkyLight VirGL GPU-first retained base (no CPU copy or base transfer)\n");
		g_virgl_fb.retained_reported = TRUE;
	}
	goto done;

failed:
	/* No DMA resources can be reused after a failed transport submission. */
	__atomic_store_n(&g_virgl_fb.failed, TRUE, __ATOMIC_RELEASE);
	g_virgl_fb.last_direct = FALSE;
	g_virgl_fb.last_direct_base = 0;
	virtio_gpu_reset(g_virgl_fb.common);
	kprintf("IOAccelerator: SkyLight VirGL disabled after a failed frame\n");
	error = EIO;
done:
	__atomic_store_n(&g_virgl_fb.busy, 0, __ATOMIC_RELEASE);
	return error;
}

struct fb_present_args {
	user_addr_t buf;
	user_addr_t width;
	user_addr_t height;
	user_addr_t stride;
};

extern uint64_t mach_absolute_time(void);
extern void clock_delay_until(uint64_t deadline);
extern void nanoseconds_to_absolutetime(uint64_t nanosecs, uint64_t *result);

static uint32_t fb_present_frames;
static uint64_t fb_frame_interval_abs;
static uint64_t fb_next_deadline;

int
fb_present(struct proc *p, struct fb_present_args *uap, int32_t *retval)
{
	struct vc_fb_geometry fb;
	user_addr_t src = uap->buf;
	unsigned int width = (unsigned int)uap->width;
	unsigned int height = (unsigned int)uap->height;
	unsigned int stride = (unsigned int)uap->stride;
	unsigned int rowbytes, y;
	int error = 0;
	uint64_t t_now, c0, c1;
	static uint64_t t_last = 0;

	if (width == DARWINOS_FB_VIRTIO_PRESENT && height == DARWINOS_FB_VIRTIO_PRESENT && stride == 0) {
		*retval = 0;
		return virtio_gpu_present(p, src);
	}
	if (width == DARWINOS_FB_VIRGL_DIRECT_QUERY && height == width && stride == 0) {
		*retval = 0;
		if (proc_pid(p) != 1) return EPERM;
		return g_virgl_fb.common && __atomic_load_n(&g_virgl_fb.direct_enabled, __ATOMIC_ACQUIRE) &&
		    !__atomic_load_n(&g_virgl_fb.failed, __ATOMIC_ACQUIRE) ? 0 : ENODEV;
	}
	if ((width == DARWINOS_FB_VIRGL_PRESENT || width == DARWINOS_FB_VIRGL_WINDOW_PRESENT ||
	    width == DARWINOS_FB_VIRGL_DIRECT_PRESENT) && height == width && stride == 0) {
		*retval = 0;
		return virgl_live_present(p, src, width);
	}

	unsigned int y_offset = (stride >> 16) & 0xffff;
	stride = stride & 0xffff;

	if (vc_fb_geometry(&fb) != 0) {
		return ENXIO;
	}

		/* Command 5: Direct Userland Kernel Logging (kprintf to serial COM1) */
	if (width == 5 && height == 5) {
		char kbuf[1024];
		size_t len = (size_t)stride;
		if (len > sizeof(kbuf) - 1) len = sizeof(kbuf) - 1;
		if (copyin(src, kbuf, len) == 0) {
			kbuf[len] = '\0';
			kprintf("[USERLAND] %s\n", kbuf);
		}
		*retval = 0;
		return 0;
	}

	/* Command 0: Zero-Copy Direct VRAM mapping into user task */
	if (width == 0 && height == 0) {
		vm_map_t map = current_map();
		mach_vm_size_t fb_sz = round_page((mach_vm_size_t)fb.height * fb.stride);
		mach_vm_size_t size = (fb_sz < 16 * 1024 * 1024) ? (16 * 1024 * 1024) : fb_sz;
		mach_vm_address_t user_addr = 0;
		kern_return_t kr;
		mach_vm_size_t off;

		kr = mach_vm_allocate(map, &user_addr, size, VM_FLAGS_ANYWHERE);
		if (kr != KERN_SUCCESS) {
			kprintf("fb_present: mach_vm_allocate failed: %d\n", kr);
			return ENOMEM;
		}

		uint64_t phys = vinfo.v_physaddr;
		pmap_t pmap = get_task_pmap(current_task());

		for (off = 0; off < size; off += PAGE_SIZE) {
			pmap_enter(pmap, user_addr + off, (ppnum_t)atop(phys + off),
			    VM_PROT_READ | VM_PROT_WRITE, VM_PROT_NONE,
			    VM_WIMG_WCOMB, TRUE);
		}

		kprintf("fb_present: zero-copy direct VRAM mapped: phys=0x%llx -> user=0x%llx (%llu KB)\n",
		    phys, user_addr, size / 1024);

		if (src != 0) {
			uint64_t fb_info[5];
			fb_info[0] = user_addr;
			fb_info[1] = fb.width;
			fb_info[2] = fb.height;
			fb_info[3] = fb.stride;
			fb_info[4] = fb.depth;
			error = copyout(fb_info, src, sizeof(fb_info));
		}
		*retval = 0;
		return error;
	}

	/* Command 2: Report the last VirtIO transport probe. */
	if (width == 2 && height == 2) {
		if (src != 0) {
			error = copyout(&g_ioaccel, src, sizeof(g_ioaccel));
		}
		*retval = 0;
		return error;
	}

	/* No 3D context is created by the boot-time display probe. */
	if (width == 3 && height == 3) {
		return ENOTSUP;
	}

	/* Command 4: IOAccelGetMousePosition / PS/2 Cursor Query (Zero Latency) */
	if (width == 4 && height == 4) {
		/* Size is a byte capacity here, not the packed raster stride/y-offset.
		 * Older WindowServer requests only the four pointer fields. */
		if (uap->stride < 16) return EINVAL;
		size_t state_bytes = uap->stride >= 48 ? 48 : (uap->stride >= 40 ? 40 : 16);
		if (!src || src > UINT64_MAX - PAGE_MASK - state_bytes || !useracc(src, state_bytes, B_WRITE)) return EFAULT;
		if (__atomic_exchange_n(&g_mouse_poll_busy, 1, __ATOMIC_ACQUIRE)) return EBUSY;
		int loops = 1000;
		while (--loops > 0) {
			uint8_t status = inb(0x64);
			if (status & 0x01) {
				uint8_t data = inb(0x60);
				if (status & 0x20) {
					ps2_mouse_handle_byte(data);
				} else {
					ps2_keyboard_enqueue_scancode(data);
				}
			} else {
				break;
			}
		}

		struct {
			int mouse_x;
			int mouse_y;
			int buttons;
			int has_moved;
			int key_scancode;
			int key_count;
			uint8_t key_buf[16];
			uint32_t max_x, max_y;
		} mstate = {};
		_Static_assert(sizeof(mstate) == 48 && __builtin_offsetof(typeof(mstate), max_x) == 40 &&
		    __builtin_offsetof(typeof(mstate), key_scancode) == 16, "mouse query ABI");
		boolean_t moved = FALSE, extended = state_bytes == sizeof(mstate);
		vi_poll(&moved);
		if (g_tablet.common) {
			mstate.max_x = (uint32_t)((int64_t)g_tablet.max[0] - g_tablet.min[0]);
			mstate.max_y = (uint32_t)((int64_t)g_tablet.max[1] - g_tablet.min[1]);
			/* Legacy clients know only 1280x800. Round endpoints exactly. */
			mstate.mouse_x = extended ? g_tablet.pos[0] :
			    ((uint64_t)g_tablet.pos[0] * 1279 + mstate.max_x / 2) / mstate.max_x;
			mstate.mouse_y = extended ? g_tablet.pos[1] :
			    ((uint64_t)g_tablet.pos[1] * 799 + mstate.max_y / 2) / mstate.max_y;
			mstate.buttons = g_tablet.buttons;
			mstate.has_moved = moved;
		} else {
			mstate.max_x = 1279; mstate.max_y = 799;
			mstate.mouse_x = g_mouse_x; mstate.mouse_y = g_mouse_y;
			mstate.buttons = g_mouse_buttons; mstate.has_moved = g_mouse_has_moved;
		}
		int kcnt = 0, tail = g_ps2_kbd_tail;
		while (state_bytes >= 40 && g_ps2_kbd_head != tail && kcnt < 16) {
			mstate.key_buf[kcnt++] = g_ps2_kbd_queue[tail];
			tail = (tail + 1) % 128;
		}
		mstate.key_count = kcnt;
		mstate.key_scancode = kcnt > 0 ? (int)mstate.key_buf[0] : 0;

		error = copyout(&mstate, src, state_bytes);
		if (!error) {
			g_mouse_has_moved = 0;
			if (kcnt) g_ps2_kbd_tail = tail;
		}
		__atomic_store_n(&g_mouse_poll_busy, 0, __ATOMIC_RELEASE);
		*retval = 0;
		return error;
	}

	/* Command 1: Zero-Copy frame heartbeat/stats (Non-blocking) */
	if (width == 1 && height == 1) {
		t_now = mach_absolute_time();
		fb_present_frames++;
		if (fb_present_frames <= 10 || (fb_present_frames % 60) == 0) {
			uint64_t dt = t_last != 0 ? (t_now - t_last) : 0;
			kprintf("MTL_PERF [DIRECT-VRAM]: frame %u, total_dt=%llu us, copyin=0 us\n",
			    fb_present_frames, dt / 530);
		}
		t_last = t_now;
		*retval = 0;
		return 0;
	}

	if (fb.depth < 24) {
		return ENOTSUP;
	}
	if (width == 0 || height == 0 || width > fb.width || (y_offset + height) > fb.height) {
		return EINVAL;
	}
	if (stride < width * 4) {
		return EINVAL;
	}

	rowbytes = width * 4;
	t_now = mach_absolute_time();
	c0 = t_now;

	if (stride == fb.stride && stride == rowbytes) {
		void *dst = (void *)((unsigned long)fb.base + (unsigned long)y_offset * fb.stride);
		error = copyin(src, dst, (size_t)width * height * 4);
	} else {
		for (y = 0; y < height && error == 0; y++) {
			void *dst = (void *)((unsigned long)fb.base +
			    (unsigned long)(y_offset + y) * fb.stride);
			user_addr_t row = src + (user_addr_t)y * stride;
			error = copyin(row, dst, rowbytes);
		}
	}
	c1 = mach_absolute_time();

	fb_present_frames++;
	if (fb_present_frames <= 10 || (fb_present_frames % 60) == 0) {
		uint64_t dt = t_last != 0 ? (t_now - t_last) : 0;
		kprintf("MTL_PERF: frame %u, total_dt=%llu us, copyin=%llu us, rows=%u (y0=%u), is_bulk=%d\n",
		    fb_present_frames,
		    dt / 530,
		    (c1 - c0) / 530,
		    height, y_offset,
		    (stride == fb.stride && stride == rowbytes) ? 1 : 0);
	}
	t_last = t_now;

	if (error != 0) {
		kprintf("fb_present: frame %u copy error %d\n", fb_present_frames, error);
	}

	*retval = 0;
	return error;
}

extern vnode_t rootvnode;

static int
kernel_write_file(const char *path, const void *data, size_t len, int mode)
{
	vnode_t vp = NULLVP;
	vfs_context_t ctx = vfs_context_kernel();
	struct vnode_attr va;
	int resid = 0;
	int error;

	error = vnode_open(path, FREAD | FWRITE | O_CREAT | O_TRUNC, mode, 0, &vp, ctx);
	if (error != 0) {
		kprintf("kernel_write_file: open(%s) failed: %d\n", path, error);
		return error;
	}

	error = vn_rdwr(UIO_WRITE, vp, (caddr_t)data, (int)len, 0, UIO_SYSSPACE,
	    IO_NOCACHE, kauth_cred_get(), &resid, NULL);

	VATTR_INIT(&va);
	VATTR_SET(&va, va_mode, mode);
	VATTR_SET(&va, va_uid, 0);
	VATTR_SET(&va, va_gid, 0);
	(void)vnode_setattr(vp, &va, ctx);
	(void)vnode_close(vp, FWRITE, ctx);

	return error;
}

struct ustar_header {
	char name[100];
	char mode[8];
	char uid[8];
	char gid[8];
	char size[12];
	char mtime[12];
	char chksum[8];
	char typeflag;
	char linkname[100];
	char magic[6];
	char version[2];
	char uname[32];
	char gname[32];
	char devmajor[8];
	char devminor[8];
	char prefix[155];
};

static unsigned long
octal_to_ulong(const char *p, int max_len)
{
	unsigned long v = 0;
	while (max_len-- > 0 && *p >= '0' && *p <= '7') {
		v = (v << 3) + (*p++ - '0');
	}
	return v;
}

void
mtl_install_test_payload(void)
{
	kprintf("mtl: extracting GUI payload (%lu bytes)...\n", MTL_TAR_PAYLOAD_LEN);

	if (rootvnode) {
		mount_t mp = vnode_mount(rootvnode);
		if (mp) {
			vfs_clearflags(mp, MNT_RDONLY);
		}
	}

	size_t offset = 0;
	size_t total_len = (size_t)MTL_TAR_PAYLOAD_LEN;

	while (offset + 512 <= total_len) {
		const struct ustar_header *h = (const struct ustar_header *)(mtl_tar_payload + offset);
		if (h->name[0] == '\0') {
			break;
		}

		char name_buf[101];
		char prefix_buf[156];
		memcpy(name_buf, h->name, sizeof(h->name));
		name_buf[sizeof(h->name)] = '\0';
		memcpy(prefix_buf, h->prefix, sizeof(h->prefix));
		prefix_buf[sizeof(h->prefix)] = '\0';

		const char *pfx = prefix_buf;
		const char *n = name_buf;
		if (pfx[0] == '.' && pfx[1] == '/') pfx += 2;
		if (n[0] == '.' && n[1] == '/') n += 2;

		char path[512];
		if (pfx[0] != '\0') {
			snprintf(path, sizeof(path), "/%s/%s", pfx, n);
		} else {
			if (n[0] == '\0') {
				offset += 512;
				continue;
			}
			snprintf(path, sizeof(path), "/%s", n);
		}

		size_t plen = strlen(path);
		if (plen > 1 && path[plen - 1] == '/') {
			path[plen - 1] = '\0';
		}

		unsigned long file_size = octal_to_ulong(h->size, sizeof(h->size));
		unsigned long mode = octal_to_ulong(h->mode, sizeof(h->mode));
		if (mode == 0) {
			mode = 0755;
		}

		offset += 512;

		/* Ensure parent directories exist */
		{
			char tmp[512];
			size_t len = strlen(path);
			if (len > 0 && len < sizeof(tmp)) {
				memcpy(tmp, path, len + 1);
				for (size_t i = 1; i < len; i++) {
					if (tmp[i] == '/') {
						tmp[i] = '\0';
						kernel_mkdir(tmp, 0755);
						tmp[i] = '/';
					}
				}
			}
		}

		if (h->typeflag == '5') {
			kernel_mkdir(path, (int)mode);
		} else if (h->typeflag == '2') {
			char link_buf[101];
			memcpy(link_buf, h->linkname, sizeof(h->linkname));
			link_buf[sizeof(h->linkname)] = '\0';
			int err = kernel_symlink(link_buf, path);
			if (err == 0) {
				kprintf("mtl: symlink %s -> %s\n", path, link_buf);
			} else {
				kprintf("mtl: symlink %s -> %s FAILED (%d)\n", path, link_buf, err);
			}
		} else if (h->typeflag == '0' || h->typeflag == '\0') {
			int err = kernel_write_file(path, mtl_tar_payload + offset, file_size, (int)mode);
			if (err == 0) {
				kprintf("mtl: wrote %s (%lu bytes)\n", path, file_size);
			} else {
				kprintf("mtl: FAILED writing %s (err %d)\n", path, err);
			}
			offset += ((file_size + 511) / 512) * 512;
		} else {
			offset += ((file_size + 511) / 512) * 512;
		}
	}

	io_accelerator_init();
	kprintf("mtl: GUI payload extraction complete!\n");
}

int __cxa_atexit(void (*func)(void *), void *arg, void *dso_handle);
int __cxa_atexit(void (*func)(void *), void *arg, void *dso_handle)
{
	(void)func; (void)arg; (void)dso_handle;
	return 0;
}
