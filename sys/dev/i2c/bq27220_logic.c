/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <sys/cdefs.h>
#ifdef _KERNEL
__KERNEL_RCSID(0, "$NetBSD$");
#endif

#ifdef _KERNEL
#include <sys/param.h>
#else
#include <sys/param.h>
#include <limits.h>
#include <stddef.h>
#endif

#include "bq27220_logic.h"

uint16_t
bq27220_decode_word(const uint8_t bytes[2])
{
	if (bytes == NULL)
		return 0;

	return (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
}

/*
 * One block of the data memory: the address, low byte first, and the values,
 * high byte first.  The result is the checksum of the block.
 */
uint8_t
bq27220_encode_block(uint16_t address, const uint16_t *values, size_t count,
    uint8_t *block)
{
	uint8_t sum = 0;

	block[0] = address & 0xff;
	block[1] = address >> 8;
	for (size_t i = 0; i < count; i++) {
		block[2 + 2 * i] = values[i] >> 8;
		block[3 + 2 * i] = values[i] & 0xff;
	}
	for (size_t i = 0; i < 2 + 2 * count; i++)
		sum += block[i];
	return (uint8_t)~sum;
}

/*
 * The current in mA for the end of a charge, from the current at which the
 * charger stops, or 0 for the default.  The chip finds the end only while the
 * current is below this value, but also only while it counts more than
 * 0.25 mAh in 40 s, thus above 22.5 mA (SLUUBD4A, Taper Current).  So take
 * more than the charger, which stops much lower for a small battery.
 */
uint16_t
bq27220_taper(uint32_t ma)
{
	if (ma == 0)
		return 0;
	if (ma > 1000)
		return 1000;
	return MIN(MAX(ma + ma / 2, 30), 1000);
}

bool
bq27220_sensor_value(enum bq27220_sensor sensor, uint16_t raw,
    int32_t *value)
{
	int32_t current;

	if (value == NULL)
		return false;

	switch (sensor) {
	case BQ27220_SENSOR_VOLTAGE:
		/* Voltage() is returned in millivolts; envsys uses microvolts. */
		if (raw > 6000)
			return false;
		*value = (int32_t)raw * 1000;
		return true;
	case BQ27220_SENSOR_CURRENT:
		/* Current() is signed milliamps, positive into the battery. */
		current = (raw & 0x8000) ? (int32_t)raw - 65536 : raw;
		*value = current * 1000;
		return true;
	case BQ27220_SENSOR_TEMPERATURE:
		/* Temperature() is 0.1 K; reject values that overflow envsys. */
		if (raw > INT32_MAX / 100000)
			return false;
		*value = (int32_t)raw * 100000;
		return true;
	case BQ27220_SENSOR_SOC:
		if (raw > 100)
			return false;
		*value = raw;
		return true;
	default:
		return false;
	}
}
