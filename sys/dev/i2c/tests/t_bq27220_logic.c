/*
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

#include "../bq27220_logic.h"

int
main(void)
{
	const uint8_t word[2] = { 0x96, 0x0b };
	const uint16_t capacity[2] = { 65, 0x1234 };
	uint8_t block[6];
	int32_t value;

	assert(bq27220_encode_block(0x929d, capacity, 2, block) == 0x49);
	assert(block[0] == 0x9d && block[1] == 0x92);
	assert(block[2] == 0 && block[3] == 65);
	assert(block[4] == 0x12 && block[5] == 0x34);
	/* In 40 s the chip has to count more than 0.25 mAh. */
	assert(bq27220_taper(0) == 0);
	assert(bq27220_taper(10) * 40 > 25 * 36);
	assert(bq27220_taper(100) == 150);
	assert(bq27220_taper(70000) == 1000);
	assert(bq27220_decode_word(word) == 2966);
	assert(bq27220_decode_word(NULL) == 0);
	assert(bq27220_sensor_value(BQ27220_SENSOR_VOLTAGE, 3850, &value));
	assert(value == 3850000);
	assert(bq27220_sensor_value(BQ27220_SENSOR_CURRENT, 0xff83, &value));
	assert(value == -125000);
	assert(bq27220_sensor_value(BQ27220_SENSOR_CURRENT, 125, &value));
	assert(value == 125000);
	assert(bq27220_sensor_value(BQ27220_SENSOR_TEMPERATURE, 2982, &value));
	assert(value == 298200000);
	assert(bq27220_sensor_value(BQ27220_SENSOR_SOC, 0, &value));
	assert(value == 0);
	assert(bq27220_sensor_value(BQ27220_SENSOR_SOC, 100, &value));
	assert(value == 100);
	assert(!bq27220_sensor_value(BQ27220_SENSOR_SOC, 101, &value));
	assert(!bq27220_sensor_value(BQ27220_SENSOR_VOLTAGE, 6001, &value));
	assert(!bq27220_sensor_value(BQ27220_SENSOR_TEMPERATURE, 65535, &value));
	assert(!bq27220_sensor_value(BQ27220_NSENSORS, 0, &value));
	assert(!bq27220_sensor_value(BQ27220_SENSOR_SOC, 100, NULL));

	return 0;
}
