/* Origin: EmberBSD - count the card commands of one SDIO receive pass. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <dev/ic/rtw88var.h>
#include <dev/sdmmc/rtw88_sdio_io.h>
#include <dev/sdmmc/rtw88_sdio_irq.h>

/* HIMR writes as 'M' (closed) and 'U' (open), then 'S' status, 'L' length. */
static char trace[64];
static unsigned int ready;

static void
note(char c)
{
	size_t n = strlen(trace);

	assert(n + 1 < sizeof(trace));
	trace[n] = c;
	trace[n + 1] = '\0';
}

int
rtw88_sdio_transfer(struct rtw88_sdio_bus *bus, enum rtw88_sdio_domain domain,
    uint32_t offset, void *data, size_t size, bool write)
{
	uint8_t *bytes = data;

	(void)bus;
	assert(domain == RTW88_SDIO_LOCAL);
	if (write) {
		assert(offset == 0x14 && size == 4);
		note(bytes[0] == 0 ? 'M' : 'U');
		return 0;
	}
	memset(bytes, 0, size);
	if (offset == 0x18) {
		note('S');
		bytes[0] = ready != 0;
	} else {
		assert(offset == 0x1c);
		note('L');
		bytes[0] = 64;
	}
	return 0;
}

int
rtw88_rx_epoch_check(struct rtw88_softc *sc, const struct rtw88_async_epoch *id)
{

	(void)sc;
	(void)id;
	return 0;
}

int
rtw88_sdio_rx_receive(struct rtw88_sdio_rx_context *ctx,
    struct rtw88_softc *sc, size_t length, const struct rtw88_async_epoch *id,
    int (*check)(void *, const struct rtw88_async_epoch *), void *cookie)
{

	(void)ctx;
	(void)sc;
	(void)id;
	(void)check;
	(void)cookie;
	assert(length == 64 && ready != 0);
	ready--;
	note('R');
	return 0;
}

static int
current(void *cookie, const struct rtw88_async_epoch *id)
{

	(void)cookie;
	(void)id;
	return 0;
}

int
main(void)
{
	static uint8_t packet[RTW88_SDIO_RX_BATCH_MAX];
	static uint8_t scratch[RTW88_SDIO_RX_BATCH_MAX];
	static uint8_t batch[RTW88_SDIO_RX_BATCH_MAX];
	struct rtw88_chip_ops chip;
	struct rtw88_softc sc;
	struct rtw88_sdio_bus bus;
	struct rtw88_sdio_rx_context ctx;
	struct rtw88_async_epoch id;
	bool again, pending;

	memset(&chip, 0, sizeof(chip));
	memset(&sc, 0, sizeof(sc));
	memset(&bus, 0, sizeof(bus));
	memset(&ctx, 0, sizeof(ctx));
	memset(&id, 0, sizeof(id));
	chip.rx_desc = (void *)&chip;
	chip.caps.rx_desc_size = 24;
	sc.sc_chip = &chip;
	sc.sc_resources_ready = sc.sc_powered = true;
	ctx.bus = &bus;
	ctx.packet = packet;
	ctx.scratch = scratch;
	ctx.batch = (void *)batch;
	ctx.packet_cap = sizeof(packet);
	ctx.scratch_cap = sizeof(scratch);

	/* The native owner closes HIMR itself: one write less per pass. */
	ready = 1;
	trace[0] = '\0';
	assert(rtw88_sdio_irq_service_masked(&ctx, &sc, &id, current, NULL,
	    &again) == 0 && !again);
	assert(strcmp(trace, "SLRS") == 0);
	trace[0] = '\0';
	ready = 0;
	assert(rtw88_sdio_irq_rearm(&bus, &pending) == 0 && !pending);
	assert(strcmp(trace, "US") == 0);

	/* The self-contained variant still closes HIMR before it reads. */
	ready = 1;
	trace[0] = '\0';
	assert(rtw88_sdio_irq_service(&ctx, &sc, &id, current, NULL,
	    &again) == 0 && !again);
	assert(strcmp(trace, "MSLRSUS") == 0);
	puts("PASS");
	return 0;
}
