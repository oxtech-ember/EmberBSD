/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 EmberBSD contributors.
 */

#ifndef _RISCV_ESPRESSIF_ESP_SLEEPVAR_H_
#define _RISCV_ESPRESSIF_ESP_SLEEPVAR_H_

/* What the light sleep needs from other drivers, with the interrupts off. */

/* Let a low level at a pin end the sleep of the chip, or no longer. */
void	esp32s31_gpio_wakeup(unsigned int, bool);
/* Report whether the unit can use the memory now. */
bool	esp_ahb_gdma_active(void);
bool	esp_axi_gdma_active(void);
bool	esp_ppa_active(void);

#endif /* _RISCV_ESPRESSIF_ESP_SLEEPVAR_H_ */
