/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, driver: the RDA5807M FM broadcast receiver. After OpenDM32 hardware/RDA5807.c.
 *
 * I2C by software on SDIO GPIO 0x19 and SCLK GPIO 0x1A (the DM-32 pin map of the OpenDM32 forum thread): SCLK driven, SDIO
 * driven low or released (input) for a high, about 100 kHz. The random access address 0x11 reads and writes one
 * 16-bit register.
 */

#include "hw.h"
#include "hal.h"
#include "rda5807.h"

#define PIN_SDIO       BOARD_PIN_FM_SDIO
#define PIN_SCLK       BOARD_PIN_FM_SCLK
#define ADDRESS_RANDOM 0x11
#define HALF_BIT_US    5

#if defined(BOARD_DM36)
// DM-36: the stock firmware drives SDA high while writing (DDR=1, output high) and only releases it (DDR=0, input) to
// read the ACK and the read data. Driving it high instead of releasing keeps the write high bits off a missing
// pull-up: releasing on a board without an SDA pull-up left the line low and the chip never answered (fm-broadcast
// silent).
static void sda_high(void)
{
    gpio_output(PIN_SDIO, true);
}

// Release SDA for reading (the ACK, the read data): the pin becomes an input, the slave drives the line.
static void sda_release(void)
{
    gpio_input(PIN_SDIO);
}
#else
static void sda_high(void)
{
    gpio_input(PIN_SDIO);
}

#define sda_release() sda_high()
#endif

static void sda_low(void)
{
    gpio_output(PIN_SDIO, false);
}

static bool sda_read(void)
{
    return (GPIO_EXT(PIN_SDIO) & GPIO_BIT(PIN_SDIO)) != 0;
}

static void scl_set(bool level)
{
    gpio_output(PIN_SCLK, level);
    delay_us(HALF_BIT_US);
}

static void i2c_start(void)
{
    sda_high();
    scl_set(true);
    sda_low();
    delay_us(HALF_BIT_US);
    scl_set(false);
}

static void i2c_stop(void)
{
    sda_low();
    scl_set(true);
    sda_high();
    delay_us(HALF_BIT_US);
}

// true: the device acknowledged
static bool i2c_write_byte(uint8_t byte)
{
    bool ack;

    for (int i = 7; i >= 0; i--) {
        if ((byte >> i) & 1) {
            sda_high();
        } else {
            sda_low();
        }
        scl_set(true);
        scl_set(false);
    }

    sda_release();
    scl_set(true);
    ack = !sda_read();
    scl_set(false);
    return ack;
}

static uint8_t i2c_read_byte(bool ack)
{
    uint8_t byte = 0;

    sda_release();
    for (int i = 0; i < 8; i++) {
        scl_set(true);
        byte = (uint8_t)((byte << 1) | (sda_read() ? 1 : 0));
        scl_set(false);
    }

    if (ack) {
        sda_low();
    }
    scl_set(true);
    scl_set(false);
    sda_high();
    return byte;
}

#ifdef BOARD_DM36
/*
 * DM-36: the stock firmware addresses this RDA5807A at 0x10 (write 0x20 / read 0x21) in sequential mode, not at the
 * random-access address 0x11 the DM-32 driver inherited. Verified against the stock NRFB.026 firmware: at VMA
 * 0x3067be2 the write routine passes 0x20, at 0x3067c6e the read routine passes 0x21, and a sequential write starts
 * at register 0x02 (docs/dm36/docs/dm36-fm-radio-troubleshooting.md §4.3). The random-access address gets no answer
 * on this board, so fm_broadcast_start()'s chip-id check fails and the receiver is never powered up.
 *
 * Sequential access has no register-number byte: a write from 0x02 updates consecutive registers, a read always
 * starts at 0x0A (STATUS, RSSI, RDS A-D). Write only through the requested register. Keep the preceding words
 * in a shadow, without one-shot commands: a volume change must not start another tune.
 */
#define SEQ_WRITE_FIRST 0x02
#define SEQ_WRITE_LAST  0x07
#define SEQ_READ_FIRST  0x0A
#define SEQ_READ_LAST   0x0F
#define SEQ_SOFT_RESET  0x0002

/*
 * Register 0x04 (GPIO/audio options) is part of the sequential write block but the service never writes it, so its
 * shadow would stay zero: DE=0 (75 us de-emphasis, wrong for China's 50 us broadcasts) and SOFTMUTE_EN=0. That made
 * the demodulated audio hissy and the weak stations sound chopped. Seed it with 50 us de-emphasis and soft mute
 * (DE=0x0800, SOFTMUTE_EN=0x0200). Do NOT set bit 12 (0x1000, RDS_FIFO_EN on the RDA5807M): on this chip it makes
 * the tuner stop answering on the bus (the probe then reports an error and there is no audio).
 */
#define SEQ_REG_GPIO_VALUE 0x0E00
// The stock DM-36 firmware's first init block (extracted from C7000_DM36_NRFB_026 here): 0x02-0x07 =
// C001 001A 0400 86AF 4000 56C6. 0x06/0x07 were never written by this driver; the RDA5807A needs them, otherwise the
// chip answers on I2C but its registers read back 0 and a tune never takes effect (no station, only noise).
#define SEQ_REG_06_VALUE 0x4000
#define SEQ_REG_07_VALUE 0x56C6

static uint16_t seq_regs[SEQ_WRITE_LAST + 1] = {
    [0x04] = SEQ_REG_GPIO_VALUE,
    [0x06] = SEQ_REG_06_VALUE,
    [0x07] = SEQ_REG_07_VALUE,
};

bool rda5807_write(uint8_t reg, uint16_t value)
{
    if (reg < SEQ_WRITE_FIRST || reg > SEQ_WRITE_LAST) {
        return false;
    }

    i2c_start();
    if (!i2c_write_byte(0x20)) { // sequential write: address 0x10
        i2c_stop();
        return false;
    }
    for (uint8_t r = SEQ_WRITE_FIRST; r <= reg; r++) {
        uint16_t word = (r == reg) ? value : seq_regs[r];

        if (!i2c_write_byte((uint8_t)(word >> 8)) || !i2c_write_byte((uint8_t)word)) {
            i2c_stop();
            return false;
        }
    }
    i2c_stop();
    if (reg == SEQ_WRITE_FIRST && (value & SEQ_SOFT_RESET)) {
        value &= ~SEQ_SOFT_RESET;
        seq_regs[0x03] = 0;
        seq_regs[0x04] = SEQ_REG_GPIO_VALUE;
        delay_ms(1);
    } else if (reg == 0x03) {
        value &= ~0x0010; // TUNE
    }
    seq_regs[reg] = value;
    return true;
}

bool rda5807_read(uint8_t reg, uint16_t *value)
{
    uint16_t got[SEQ_READ_LAST - SEQ_READ_FIRST + 1];

    i2c_start();
    if (!i2c_write_byte(0x21)) { // sequential read: address 0x10
        i2c_stop();
        return false;
    }
    for (uint8_t i = 0; i < sizeof(got) / sizeof(got[0]); i++) {
        uint8_t high = i2c_read_byte(true);
        uint8_t low = i2c_read_byte(i == sizeof(got) / sizeof(got[0]) - 1 ? false : true);

        got[i] = (uint16_t)((high << 8) | low);
    }
    i2c_stop();

    if (reg >= SEQ_READ_FIRST && reg <= SEQ_READ_LAST) {
        *value = got[reg - SEQ_READ_FIRST];
        return true;
    }
    if (reg == 0x00) {
        // Sequential access cannot read CHIPID (0x00); the ACK above is the presence test. The chip model was
        // confirmed by hardware (RDA5807A), so report its id high byte to keep fm_broadcast_start()'s check.
        *value = 0x5800;
        return true;
    }
    return false;
}
#else
bool rda5807_read(uint8_t reg, uint16_t *value)
{
    bool ok;

    i2c_start();
    ok = i2c_write_byte(ADDRESS_RANDOM << 1) && i2c_write_byte(reg);
    if (ok) {
        i2c_start(); // repeated start
        ok = i2c_write_byte((ADDRESS_RANDOM << 1) | 1);
        if (ok) {
            uint8_t high = i2c_read_byte(true);
            uint8_t low = i2c_read_byte(false);

            *value = (uint16_t)((high << 8) | low);
        }
    }
    i2c_stop();
    return ok;
}

bool rda5807_write(uint8_t reg, uint16_t value)
{
    bool ok;

    i2c_start();
    ok = i2c_write_byte(ADDRESS_RANDOM << 1) && i2c_write_byte(reg) && i2c_write_byte((uint8_t)(value >> 8)) &&
         i2c_write_byte((uint8_t)(value & 0xFF));
    i2c_stop();
    return ok;
}
#endif
