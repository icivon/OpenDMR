#ifndef DM32_HW_H
#define DM32_HW_H

#include <stdint.h>
#include <stdbool.h>
#include "board.h"

#define BITSET(n) (0x01UL << (n))
#define RAM_CODE
#define GPIO_BIT(pin) BITSET((pin) & 31)
uint32_t gpio_ext_stub(uint32_t pin);
#define GPIO_EXT(pin) gpio_ext_stub(pin)

#endif
