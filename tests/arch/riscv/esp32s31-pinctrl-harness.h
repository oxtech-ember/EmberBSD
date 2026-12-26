/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#define __BIT(n) (UINT32_C(1) << (n))
#define __BITS(h, l) ((UINT32_MAX >> (31 - ((h) - (l)))) << (l))
#define __SHIFTIN(v, m) ((v) << __builtin_ctz(m))
#undef be32toh
#define be32toh(v) __builtin_bswap32(v)
static uint32_t
be32dec(const void *p)
{
	uint32_t v;
	memcpy(&v, p, 4);
	return be32toh(v);
}
typedef void *device_t;
#define GPIO_PIN_INPUT 0x1
#define GPIO_PIN_OUTPUT 0x2
#define GPIO_PIN_INOUT 0x4
#define GPIO_PIN_OPENDRAIN 0x8
#define GPIO_PIN_PUSHPULL 0x10
#define GPIO_PIN_TRISTATE 0x20
#define GPIO_PIN_PULLUP 0x40
#define GPIO_PIN_PULLDOWN 0x80
typedef struct {
	int pin_num, pin_caps, pin_mapped;
} gpio_pin_t;
struct gpio_chipset_tag {
	void *gp_cookie;
};
#define KASSERT(x) assert(x)
#define mutex_owned(x) 1
#define KM_SLEEP 0
#define kmem_zalloc(size, flags) calloc(1, size)
#define kmem_free(p, size) free(p)
typedef int bus_space_tag_t;
typedef unsigned int bus_space_handle_t;
typedef unsigned int bus_size_t;
typedef int kmutex_t;
#define device_private(x) (x)
static void
mutex_enter(kmutex_t *x)
{
	(void)x;
}
static void
mutex_exit(kmutex_t *x)
{
	(void)x;
}
static uint32_t reg[3][1024];
static unsigned int writes;
static uint32_t
bus_space_read_4(int tag, unsigned int handle, unsigned int off)
{
	(void)tag;
	assert(handle < 3 && off / 4 < 1024);
	return reg[handle][off / 4];
}
static void
bus_space_write_4(int tag, unsigned int handle, unsigned int off, uint32_t val)
{
	(void)tag;
	assert(handle < 3 && off / 4 < 1024);
	reg[handle][off / 4] = val;
	writes++;
}
static uint32_t cells[2];
static unsigned int ncells, props;
enum {
	INPUT = 1,
	OUTPUT = 2,
	PULLUP = 4,
	PULLDOWN = 8,
	OD = 16,
	HIGH = 32,
	LOW = 64,
	DISIN = 128,
	DISOUT = 256,
	PUSH = 512,
	NOBIAS = 1024
};
static int
fdtbus_get_phandle_from_native(uint32_t x)
{
	return (int)x;
}
static int
OF_child(int x)
{
	return x == 100 ? 1 : 0;
}
static int
OF_peer(int x)
{
	(void)x;
	return 0;
}
static const void *
fdtbus_get_prop(int g, const char *name, int *len)
{
	assert(g == 1);
	assert(!strcmp(name, "pinmux"));
	*len = ncells * 4;
	return cells;
}
static int
of_hasprop(int g, const char *name)
{
	(void)g;
	struct {
		const char *name;
		int bit;
	} p[] = {{"input-enable", INPUT},    {"output-enable", OUTPUT},
	         {"bias-pull-up", PULLUP},   {"bias-pull-down", PULLDOWN},
	         {"drive-open-drain", OD},   {"output-high", HIGH},
	         {"output-low", LOW},        {"input-disable", DISIN},
	         {"output-disable", DISOUT}, {"drive-push-pull", PUSH},
	         {"bias-disable", NOBIAS}};
	for (unsigned int i = 0; i < sizeof(p) / sizeof(p[0]); i++)
		if (!strcmp(name, p[i].name))
			return !!(props & p[i].bit);
	return 0;
}
typedef unsigned int u_int;
#define IPL_VM 6
#define FDT_INTR_MPSAFE 1
#define __arraycount(a) (sizeof(a) / sizeof(*(a)))
#define device_xname(x) "gpio"
#define aprint_error_dev(...) ((void)0)
#define xc_barrier(x) ((void)0)
#define ffs32(x) __builtin_ffs((int)(x))
static int parents;
static void *
fdtbus_intr_establish_xname(int phandle, u_int index, int ipl, int flags,
    int (*func)(void *), void *arg, const char *xname)
{
	(void)phandle;
	(void)index;
	(void)ipl;
	(void)flags;
	(void)func;
	(void)arg;
	(void)xname;
	parents++;
	return &parents;
}
#include "esp32s31_gpio_logic.h"
