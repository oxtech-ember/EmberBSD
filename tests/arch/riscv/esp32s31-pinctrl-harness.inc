/* SPDX-License-Identifier: BSD-2-Clause */
#define CELL(pin, in, out) ((pin) | ((in) << 6) | ((out) << 15))
static int calls[2];
static int
handler(void *arg)
{
	calls[*(int *)arg]++;
	return 1;
}
static void
test_interrupts(void)
{
	static struct esp_gpio_softc sc = {.gpio = 0, .iomux = 1};
	static int ids[2] = {0, 1};
	u_int falling[2] = {be32toh(6), be32toh(2)};
	u_int both[2] = {be32toh(34 + 1), be32toh(3)};
	u_int level[2] = {be32toh(7), be32toh(8)};
	void *a, *b;

	memset(reg, 0, sizeof(reg));
	assert(esp_gpio_intr_establish(&sc, level, IPL_VM, FDT_INTR_MPSAFE,
	    handler, &ids[0], NULL) == NULL && parents == 0);
	assert(esp_gpio_intr_establish(&sc, falling, IPL_VM + 1,
	    FDT_INTR_MPSAFE, handler, &ids[0], NULL) == NULL);
	a = esp_gpio_intr_establish(&sc, falling, IPL_VM, FDT_INTR_MPSAFE,
	    handler, &ids[0], NULL);
	b = esp_gpio_intr_establish(&sc, both, IPL_VM, FDT_INTR_MPSAFE,
	    handler, &ids[1], NULL);
	assert(a != NULL && b != NULL && parents == 1);
	assert(esp_gpio_intr_establish(&sc, falling, IPL_VM, FDT_INTR_MPSAFE,
	    handler, &ids[0], NULL) == NULL);
	assert(reg[0][GPIO_PIN(6) / 4] == (2u << 7 | 1u << 13));
	assert(reg[0][GPIO_PIN(35) / 4] == (3u << 7 | 1u << 13));
	assert((reg[1][6] & (IOMUX_INPUT | IOMUX_PULLUP)) ==
	    (IOMUX_INPUT | IOMUX_PULLUP));
	assert(esp_gpio_intr(&sc) == 0);
	reg[0][GPIO_INT / 4] = 1u << 6 | 1u << 9;
	assert(esp_gpio_intr(&sc) == 1 && calls[0] == 1 && calls[1] == 0);
	assert(reg[0][GPIO_STATUS_CLR / 4] == (1u << 6 | 1u << 9));
	reg[0][GPIO_INT / 4] = 0;
	reg[0][GPIO_INT1 / 4] = 1u << 3 | 1u << 31;
	assert(esp_gpio_intr(&sc) == 1 && calls[0] == 1 && calls[1] == 1);
	assert(reg[0][GPIO_STATUS1_CLR / 4] == (1u << 3 | 1u << 31));
	esp_gpio_intr_disestablish(&sc, a);
	assert(reg[0][GPIO_PIN(6) / 4] == 0);
	assert(esp_gpio_intr_establish(&sc, falling, IPL_VM, FDT_INTR_MPSAFE,
	    handler, &ids[0], NULL) == a);
	memset(reg, 0, sizeof(reg));
	writes = 0;
}
/* A driver does not get a pin that a program uses, and the other way. */
static void
test_programs(void)
{
	static struct esp_gpio_softc sc = {.gpio = 0, .iomux = 1};
	static int id;
	const uint32_t gpio[3] = {0, be32toh(38), 0};
	const uint32_t ref = be32toh(100);
	u_int intr[2] = {be32toh(38), be32toh(2)};
	void *p;

	memset(reg, 0, sizeof(reg));
	sc.gpio_user = UINT64_C(1) << 38;
	writes = 0;
	ncells = 1;
	props = INPUT;
	cells[0] = be32toh(CELL(38, 55, 511));
	assert(esp_gpio_acquire(&sc, gpio, sizeof(gpio), GPIO_PIN_INPUT) == NULL);
	assert(esp_gpio_intr_establish(&sc, intr, IPL_VM, FDT_INTR_MPSAFE,
	    handler, &id, NULL) == NULL);
	assert(esp_gpio_set_config(&sc, &ref, 4) == EBUSY && writes == 0);
	sc.gpio_user = 0;
	p = esp_gpio_acquire(&sc, gpio, sizeof(gpio), GPIO_PIN_INPUT);
	assert(p != NULL && sc.pins[38].pin_mapped && sc.pins[38].pin_caps == 0);
	esp_gpio_release(&sc, p);
	assert(!sc.pins[38].pin_mapped && sc.pins[38].pin_caps != 0);
	p = esp_gpio_intr_establish(&sc, intr, IPL_VM, FDT_INTR_MPSAFE, handler,
	    &id, NULL);
	assert(p != NULL && sc.pins[38].pin_mapped);
	esp_gpio_intr_disestablish(&sc, p);
	assert(!sc.pins[38].pin_mapped);
	assert(esp_gpio_set_config(&sc, &ref, 4) == 0 && sc.pins[38].pin_mapped);
	memset(reg, 0, sizeof(reg));
	writes = 0;
	parents = 0;
}
int
main(void)
{
	struct esp_gpio_softc sc = {.gpio = 0, .iomux = 1};
	uint32_t ref = __builtin_bswap32(100);
	test_programs();
	test_interrupts();
	ncells = 1;
	props = INPUT | OUTPUT;
	cells[0] = __builtin_bswap32(CELL(51, 54, 54));
	reg[0][GPIO_INSEL(54) / 4] = 0xf0000000;
	reg[0][GPIO_OUTSEL(51) / 4] = 0xf0000000;
	assert(esp_gpio_set_config(&sc, &ref, 4) == 0);
	assert(reg[0][GPIO_INSEL(54) / 4] ==
	       (0xf0000000 | GPIO_IN_MATRIX | 51));
	assert(reg[0][GPIO_OUTSEL(51) / 4] == (0xf0000000 | 54));
	assert((reg[1][51] & (IOMUX_FUNC | IOMUX_INPUT)) ==
	       (IOMUX_GPIO | IOMUX_INPUT));
	unsigned int before = writes;
	cells[0] = __builtin_bswap32(CELL(29, 54, 54));
	assert(esp_gpio_set_config(&sc, &ref, 4) == EINVAL && writes == before);
	cells[0] = __builtin_bswap32(CELL(51, 54, 54));
	props = INPUT | OUTPUT | DISOUT;
	assert(esp_gpio_set_config(&sc, &ref, 4) == EINVAL && writes == before);
	props = INPUT | OUTPUT;
	sc.pin_owner[51] = 101;
	assert(esp_gpio_set_config(&sc, &ref, 4) == EBUSY && writes == before);
	/* A previous peripheral OE must not keep driving an input-only pad. */
	props = INPUT;
	cells[0] = __builtin_bswap32(CELL(40, 55, 511));
	reg[0][GPIO_OUTSEL(40) / 4] = 7;
	assert(esp_gpio_set_config(&sc, &ref, 4) == 0);
	assert((reg[0][GPIO_OUTSEL(40) / 4] & GPIO_OUT_FIELDS) ==
	    (GPIO_OUT_GPIO | GPIO_OUT_OEN_GPIO));
	assert(reg[0][GPIO_EN1_CLR / 4] == (1u << 8));
	return 0;
}
