#ifndef DM32_HAL_H
#define DM32_HAL_H

#include <stdint.h>
#include <stdbool.h>

void delay_us(uint32_t us);
void delay_ms(uint32_t ms);
void gpio_output(uint32_t pin, bool level);
void gpio_input(uint32_t pin);

#endif
