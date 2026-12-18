/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 * DM36 adaptation by BG2LNY
 *
 * OpenDMR, DM-36 only: UART2 (0x14090000), the LytLink Bluetooth module at
 * 115200 8N1. The stock firmware polls the TX FIFO and the receive happens in
 * the Bluetooth task (no UART2 interrupt); the block is the same 16550-like
 * one as UART0 / UART1, so only its base and setup live here.
 *
 * The register helpers and clock_apb_hz come from the shared hal/hw headers;
 * nothing in drivers/uart.c is modified.
 */

#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "uart2_dm36.h"

#define UART2_BASE 0x14090000

#define UART_RBR(b) REG((b) + 0x00)
#define UART_THR(b) REG((b) + 0x00)
#define UART_DLL(b) REG((b) + 0x00)
#define UART_DLH(b) REG((b) + 0x04)
#define UART_IER(b) REG((b) + 0x04)
#define UART_FCR(b) REG((b) + 0x08)
#define UART_LCR(b) REG((b) + 0x0c)
#define UART_MCR(b) REG((b) + 0x10)
#define UART_LSR(b) REG((b) + 0x14)
#define UART_USR(b) REG((b) + 0x7c)

// Snapshot of the block for dm32dbg: DLL, DLH, IER, FCR, LCR, MCR, LSR, USR, then IO_DIPLEX0 and 0x17000078.
volatile uint32_t uart2_regs[10];

// The stock UART2 pad routing (0x1c96a / 0x1c97c). Bit 17 is left alone here: backlight_set_percent() claims it
// for the lamp pad, and the DM-36 stock firmware clears 13-16 the same way at init while running the same
// backlight driver, so the UART2 pads cannot all depend on 17.
void uart2_restore_mux(void)
{
    IO_DIPLEX0 &= 0xFFFE3FFF;
    REG(0x17000078) = (REG(0x17000078) & ~0xFF00u) | 0x2100u;
}

void uart2_init(uint32_t baud)
{
    uint32_t divisor = ((clock_apb_hz >> 4) / baud);

    // The stock firmware's UART2 set-up (0x1c96a / 0x1c97c): route the UART2 pads before the registers.
    IO_DIPLEX0 &= 0xFFFE1FFF;
    REG(0x17000078) = (REG(0x17000078) & ~0xFF00u) | 0x2100u;

    UART_LCR(UART2_BASE) |= (1 << 7);
    UART_DLL(UART2_BASE) = divisor & 0xff;
    UART_DLH(UART2_BASE) = (divisor >> 8) & 0xff;
    UART_LCR(UART2_BASE) &= ~(1 << 7);
    UART_IER(UART2_BASE) = 0x00; // polled; the Bluetooth task calls uart2_read()
    UART_LCR(UART2_BASE) = 0x03;                             // 8N1; clear stale parity/stop settings
    UART_FCR(UART2_BASE) = (0x01 << 6) | (0x02 << 4) | 0x07; // FIFOs reset and on, rx trigger 1, tx trigger 2
}

void RAM_CODE uart2_write(const uint8_t *data, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++) {
        uint32_t wait = 0;

        while ((UART_USR(UART2_BASE) & 0x02) == 0) {
            // transmit FIFO full. Bounded: a dead block (no functional clock) would otherwise hang the caller
            // holding uart2_mutex forever. At 115200 a byte drains in ~87 us; 200k iterations is far past that.
            if (++wait > 200000) {
                return;
            }
        }
        UART_THR(UART2_BASE) = data[i];
    }
}

bool RAM_CODE uart2_read(uint8_t *c)
{
    if ((UART_LSR(UART2_BASE) & 0x01) == 0) {
        return false;
    }
    *c = (uint8_t)UART_RBR(UART2_BASE);
    return true;
}

// Internal loopback (MCR bit 4): does the block's shift logic run at all? Unlike the earlier bench note, this
// reads MCR back and records every register, so a dead clock, a stuck THRE or a lost LOOP bit are told apart.
bool uart2_loopback_test(void)
{
    uint32_t mcr_save = UART_MCR(UART2_BASE);
    bool ok = false;

    while ((UART_LSR(UART2_BASE) & 0x01) != 0) {
        (void)UART_RBR(UART2_BASE); // drain
    }
    UART_MCR(UART2_BASE) = mcr_save | 0x10;

    if ((UART_MCR(UART2_BASE) & 0x10) != 0) {
        UART_THR(UART2_BASE) = 0x55;
        for (uint32_t i = 0; i < 500000; i++) {
            if ((UART_LSR(UART2_BASE) & 0x01) != 0) {
                break;
            }
        }
        ok = ((UART_LSR(UART2_BASE) & 0x01) != 0) && (((uint8_t)UART_RBR(UART2_BASE)) == 0x55);
    }
    UART_MCR(UART2_BASE) = mcr_save & ~0x10u;

    uart2_regs[0] = UART_DLL(UART2_BASE);
    uart2_regs[1] = UART_DLH(UART2_BASE);
    uart2_regs[2] = UART_IER(UART2_BASE);
    uart2_regs[3] = UART_FCR(UART2_BASE);
    uart2_regs[4] = UART_LCR(UART2_BASE);
    uart2_regs[5] = UART_MCR(UART2_BASE);
    uart2_regs[6] = UART_LSR(UART2_BASE);
    uart2_regs[7] = UART_USR(UART2_BASE);
    uart2_regs[8] = IO_DIPLEX0;
    uart2_regs[9] = REG(0x17000078);
    return ok;
}
