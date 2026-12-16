// The 25Q128 on SPI0 played on the PC, so src/drivers/flash.c runs unchanged.
#ifndef FLASHSIM_H
#define FLASHSIM_H

#include <stdbool.h>
#include <stdint.h>
#include "flash.h"

extern uint8_t flashsim_memory[FLASH_SIZE];
extern unsigned flashsim_erases, flashsim_pages;
extern int flashsim_ops_left; // erases and page programs until the power goes; -1: no cut
extern void *flashsim_task;  // xTaskGetCurrentTaskHandle(): the running task, as a test sets it

void flashsim_reset(void); // all 0xFF, counters zeroed, no cut

#endif
