/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 * DM36 adaptation by BG2LNY
 * Redistribution and use: see LICENSE (BSD-style, non-commercial without written permission).
 */

/*
 * DM-36: find the RDA5807 and its I2C pins.
 *
 * The RadioFoundry DM-36 board map identifies SDIO 0x19, SCLK 0x1A and active-low enable 0x1D. The enable must be
 * asserted before probing; the known bus pair is tested directly because the initial GPIO directions mark those pins
 * as outputs, so the generic GPIO self-test skips them.
 *
 * Every pad first has to prove it is a controllable GPIO: one whose IO_DIPLEX still selects another function ignores
 * DDR and its EXT bit mirrors that function, which is how an earlier version produced false acknowledges.
 *
 * Usage from the debug link (no menu entry, no boot cost):
 *
 *     py tools/debug/dm32dbg.py call dm36_fm_selftest
 *     py tools/debug/dm32dbg.py mr fm_selftest 3 --width 4      -> bitmaps of pads usable as an I2C line
 *
 *     py tools/debug/dm32dbg.py call dm36_fm_probe <sclk> [addr]
 *     py tools/debug/dm32dbg.py mr fm_probe_count 1 --width 4
 *     py tools/debug/dm32dbg.py mr fm_probe_hits 16 --width 4   -> (SCLK << 8) | SDIO
 *     py tools/debug/dm32dbg.py mr fm_probe_ids 16 --width 4    -> CHIP ID returned by that pair
 *     py tools/debug/dm32dbg.py mr fm_ack_count 1 --width 4     -> pairs that acknowledged but read no valid ID
 *     py tools/debug/dm32dbg.py mr fm_ack_hits 32 --width 4     -> those pairs, and fm_ack_ids their reading
 *
 * addr is the 8-bit write address: 0x22 (default, random access) or 0x20 (sequential access).
 */

#include "hw.h"
#include "hal.h"

#define HALF_BIT_US       20 // about 25 kHz: slow enough that a loaded line has settled before it is sampled
#define ADDRESS_RANDOM    0x22
#define ADDRESS_SEQ       0x20
#define ADDRESS_RESERVED  0x7E // nothing answers here: the control that tells a device from a stuck-low line
#define REG_CHIP_ID       0x00
#define CHIP_ID_HIGH      0x58 // RDA5807 family

#define PIN_COUNT         96
#define MAX_HITS          32
#define I2C2_BASE_I       0x14080000 // the DesignWare I2C the RTC sits on

uint32_t fm_selftest[3];       // bit per pad: 1 = drives both ways, so it can carry an I2C line
uint32_t fm_selftest_count;
uint32_t fm_probe_hits[MAX_HITS]; // acknowledged and answered 0x58xx: (SCLK << 8) | SDIO
uint32_t fm_probe_ids[MAX_HITS];
uint32_t fm_probe_count;
uint32_t fm_ack_hits[MAX_HITS];   // acknowledged but answered something else
uint32_t fm_ack_ids[MAX_HITS];
uint32_t fm_ack_count;
uint32_t fm_bogus_count;          // pairs that also "acknowledged" the reserved address: no device behind them

// Pads that belong to something else on this board. They are never driven: PTT would key the transmitter, the keypad
// rows and columns (driven/sensed in turn) would look like a press, and the power-key sense would switch the radio off.
static const uint8_t excluded[] = {
    16,                 // 0x10 PWR_SWCHECK
    BOARD_PIN_FM_ENABLE, // active-low RDA5807 enable, not an I2C candidate
    37, 41, 43,         // SK1, SK2, PTT
    71, 72, 73, 74, 75, // keypad rows (DM-36: 71-75)
    49, 50, 51, 52,     // keypad columns (DM-36: GPIOB_EXT 20:17)
};

static bool is_excluded(uint32_t pin)
{
    for (uint32_t i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++) {
        if (excluded[i] == pin) {
            return true;
        }
    }
    return false;
}

static bool usable(uint32_t pin)
{
    return pin < PIN_COUNT && (fm_selftest[pin >> 5] & (1u << (pin & 31))) != 0;
}

static void fm_receiver_enable(bool on)
{
    gpio_output(BOARD_PIN_FM_ENABLE, !on);
}

// Internal pull-ups are what lets a released line read high when the board has none.
static void pullup_set(uint32_t pin, bool on)
{
    volatile uint32_t *reg = (pin < 32) ? &IOMGR_REN_REG0 : ((pin < 64) ? &IOMGR_REN_REG1 : &IOMGR_REN_REG2);

    if (on) {
        *reg |= GPIO_BIT(pin);
    } else {
        *reg &= ~GPIO_BIT(pin);
    }
}

static bool line_read(uint32_t pin)
{
    return (GPIO_EXT(pin) & GPIO_BIT(pin)) != 0;
}

// A pad can only carry a bus if it follows DDR: driven high it reads high, driven low it reads low.
static bool pin_can_drive(uint32_t pin)
{
    bool high;
    bool low;

    gpio_output(pin, true);
    delay_us(HALF_BIT_US * 2);
    high = line_read(pin);

    gpio_output(pin, false);
    delay_us(HALF_BIT_US * 2);
    low = line_read(pin);

    gpio_input(pin);
    delay_us(HALF_BIT_US * 2);

    return high && !low;
}

__attribute__((used)) void dm36_fm_selftest(void)
{
    uint32_t saved_ren0 = IOMGR_REN_REG0;
    uint32_t saved_ren1 = IOMGR_REN_REG1;
    uint32_t saved_ren2 = IOMGR_REN_REG2;

    fm_selftest[0] = 0;
    fm_selftest[1] = 0;
    fm_selftest[2] = 0;
    fm_selftest_count = 0;

    for (uint32_t pin = 0; pin < PIN_COUNT; pin++) {
        // Pads the firmware already drives are left alone: their level says nothing and changing it would disturb
        // whatever they control.
        if (GPIO_DDR(pin) & GPIO_BIT(pin)) {
            continue;
        }
        if (is_excluded(pin)) {
            continue;
        }
        pullup_set(pin, true);
        if (pin_can_drive(pin)) {
            fm_selftest[pin >> 5] |= 1u << (pin & 31);
            fm_selftest_count++;
        }
    }

    IOMGR_REN_REG0 = saved_ren0;
    IOMGR_REN_REG1 = saved_ren1;
    IOMGR_REN_REG2 = saved_ren2;
}

static void sda_release(uint32_t pin)
{
    gpio_input(pin);
    delay_us(HALF_BIT_US);
}

static void sda_drive_low(uint32_t pin)
{
    gpio_output(pin, false);
    delay_us(HALF_BIT_US);
}

static void scl_set(uint32_t pin, bool level)
{
    gpio_output(pin, level);
    delay_us(HALF_BIT_US);
}

static void start(uint32_t sclk, uint32_t sda)
{
    sda_release(sda);
    scl_set(sclk, true);
    sda_drive_low(sda);
    scl_set(sclk, false);
}

static void stop(uint32_t sclk, uint32_t sda)
{
    sda_drive_low(sda);
    scl_set(sclk, true);
    sda_release(sda);
    scl_set(sclk, false);
}

static bool write_byte(uint32_t sclk, uint32_t sda, uint8_t byte)
{
    bool ack;

    for (int i = 7; i >= 0; i--) {
        if ((byte >> i) & 1) {
            sda_release(sda);
        } else {
            sda_drive_low(sda);
        }
        scl_set(sclk, true);
        scl_set(sclk, false);
    }

    sda_release(sda);
    scl_set(sclk, true);
    delay_us(HALF_BIT_US * 4); // let a released line reach high through the weak pull-up before sampling
    ack = !line_read(sda);
    scl_set(sclk, false);

    // A device releases SDA once the clock falls. A line that stays low is a pad that never gets back up (no
    // pull-up, or something holding it down), and reading it produced the all-zero chip ids of earlier runs.
    delay_us(HALF_BIT_US * 4);
    if (ack && !line_read(sda)) {
        return false;
    }

    return ack;
}

static uint8_t read_byte(uint32_t sclk, uint32_t sda, bool ack)
{
    uint8_t value = 0;

    sda_release(sda);
    for (int i = 7; i >= 0; i--) {
        scl_set(sclk, true);
        delay_us(HALF_BIT_US * 4); // same settle: a slave's 1 is a released line here
        if (line_read(sda)) {
            value |= (uint8_t)(1u << i);
        }
        scl_set(sclk, false);
    }

    // Master acknowledge: drive low for the ninth clock, or release it to end the read.
    if (ack) {
        sda_drive_low(sda);
    } else {
        sda_release(sda);
    }
    scl_set(sclk, true);
    scl_set(sclk, false);
    return value;
}

static bool read_register(uint32_t sclk, uint32_t sda, uint8_t address, uint8_t reg, uint16_t *value)
{
    uint8_t high;
    uint8_t low;

    start(sclk, sda);
    if (!write_byte(sclk, sda, address) || !write_byte(sclk, sda, reg)) {
        stop(sclk, sda);
        return false;
    }

    start(sclk, sda);
    if (!write_byte(sclk, sda, address | 1)) {
        stop(sclk, sda);
        return false;
    }

    high = read_byte(sclk, sda, true);
    low = read_byte(sclk, sda, false);
    stop(sclk, sda);

    *value = ((uint16_t)high << 8) | low;
    return true;
}

static void probe_pair(uint32_t sclk, uint32_t sda, uint8_t address)
{
    uint16_t id;

    pullup_set(sclk, true);
    pullup_set(sda, true);
    gpio_input(sclk);
    gpio_input(sda);
    delay_us(HALF_BIT_US * 4);

    // Without a high on both lines the ACK test would read a stuck low as an acknowledge (open or loaded board).
    if (!line_read(sda) || !line_read(sclk)) {
        return;
    }

    // Negative control: no device sits at the reserved address 0x7E. One that answers it is a line that merely
    // stays low, not a chip.
    start(sclk, sda);
    if (write_byte(sclk, sda, ADDRESS_RESERVED)) {
        stop(sclk, sda);
        fm_bogus_count++;
        return;
    }
    stop(sclk, sda);

    if (!read_register(sclk, sda, address, REG_CHIP_ID, &id)) {
        return;
    }

    if ((id >> 8) == CHIP_ID_HIGH) {
        if (fm_probe_count < MAX_HITS) {
            fm_probe_hits[fm_probe_count] = (sclk << 8) | sda;
            fm_probe_ids[fm_probe_count] = id;
            fm_probe_count++;
        }
    } else if (fm_ack_count < MAX_HITS) {
        fm_ack_hits[fm_ack_count] = (sclk << 8) | sda;
        fm_ack_ids[fm_ack_count] = id;
    }

    fm_ack_count++;
}

// Kept in the image by -Wl,--undefined=dm36_fm_probe (Makefile): only the debug link calls it.
__attribute__((used)) void dm36_fm_probe(uint32_t sclk, uint32_t address)
{
    uint32_t saved_ren0 = IOMGR_REN_REG0;
    uint32_t saved_ren1 = IOMGR_REN_REG1;
    uint32_t saved_ren2 = IOMGR_REN_REG2;

    fm_probe_count = 0;
    fm_ack_count = 0;
    fm_bogus_count = 0;

    fm_receiver_enable(true);
    dm36_fm_selftest();

    if (address == 0) {
        address = ADDRESS_RANDOM;
    }

    if (sclk == 0 || sclk == BOARD_PIN_FM_SCLK) {
        probe_pair(BOARD_PIN_FM_SCLK, BOARD_PIN_FM_SDIO, (uint8_t)address);
    }

    for (uint32_t s = 0; s < PIN_COUNT; s++) {
        if (!usable(s)) {
            continue;
        }
        if (sclk != 0 && s != sclk) {
            continue;
        }
        for (uint32_t sda = 0; sda < PIN_COUNT; sda++) {
            if (sda != s && usable(sda)) {
                probe_pair(s, sda, (uint8_t)address);
            }
        }
    }

    IOMGR_REN_REG0 = saved_ren0;
    IOMGR_REN_REG1 = saved_ren1;
    IOMGR_REN_REG2 = saved_ren2;
    fm_receiver_enable(false);
}

/* ---------------- the RTC's hardware I2C bus ----------------
 * The FM chip answers no pad that can be driven as a GPIO. If the board wired it to the SoC's own I2C controller
 * instead, its two pads are muxed to that function and no bit-banging reaches them, but the controller can still say
 * whether anyone is out there: a device is present when the transfer is not aborted with an address NACK.
 *
 * Only reads are issued, so nothing on an unknown bus gets a stray register write; the RTC (0x70) is on this bus and
 * survives them (a read at its current pointer).
 */
#define I2C2_TAR_REG        REG(I2C2_BASE_I + 0x04)
#define I2C2_DATA_CMD_REG   REG(I2C2_BASE_I + 0x10)
#define I2C2_CLR_INTR_REG   REG(I2C2_BASE_I + 0x40)
#define I2C2_CLR_ABRT_REG   REG(I2C2_BASE_I + 0x54)
#define I2C2_ENABLE_REG     REG(I2C2_BASE_I + 0x6C)
#define I2C2_STATUS_REG     REG(I2C2_BASE_I + 0x70)
#define I2C2_ABRT_SRC_REG   REG(I2C2_BASE_I + 0x80)
#define I2C2_ENABLE_ST_REG  REG(I2C2_BASE_I + 0x9C)
#define I2C2_START_REG      REG(I2C2_BASE_I + 0xA0)

#define I2C_STATUS_ACTIVITY  0x01
#define I2C_STATUS_RFNE      0x08
#define I2C_CMD_READ         0x100
#define I2C_ABRT_ADDR_NACK   0x01

uint32_t fm_i2c_found[3]; // bit per 7-bit address: a device acknowledged it
uint32_t fm_i2c_count;
uint32_t fm_i2c_abort;    // the last abort source: 1 = address NACK (nobody home)
uint32_t fm_i2c_ran;      // transfers the controller actually drove a bus for

static bool i2c2_present(uint8_t address)
{
    bool aborted;
    bool ran = false;

    I2C2_ENABLE_REG = 0x00;
    (void)I2C2_CLR_INTR_REG;
    (void)I2C2_CLR_ABRT_REG;
    I2C2_TAR_REG = address;
    I2C2_ENABLE_REG = 0x01;
    I2C2_DATA_CMD_REG = I2C_CMD_READ;
    I2C2_START_REG = 0x01;

    // The address byte, its acknowledge and the data byte: about 180 us at 100 kHz. Without this the status reads
    // "idle" before the transfer has begun, which made every address look present in the first run.
    delay_us(50);
    for (uint32_t us = 0; us < 2000; us++) {
        if (I2C2_STATUS_REG & I2C_STATUS_ACTIVITY) {
            ran = true;
        } else if (ran) {
            break;
        }
        delay_us(1);
    }
    if (ran) {
        fm_i2c_ran++;
    }

    aborted = (I2C2_ABRT_SRC_REG & I2C_ABRT_ADDR_NACK) != 0;
    fm_i2c_abort = I2C2_ABRT_SRC_REG;

    I2C2_START_REG = 0x00;
    I2C2_ENABLE_REG = 0x00;
    for (uint32_t us = 0; us < 2000; us++) {
        if ((I2C2_ENABLE_ST_REG & 0x01) == 0) {
            break;
        }
        delay_us(1);
    }
    while (I2C2_STATUS_REG & I2C_STATUS_RFNE) {
        (void)I2C2_DATA_CMD_REG;
    }

    return !aborted;
}

// Kept in the image by -Wl,--undefined=dm36_fm_i2c_scan (Makefile).
__attribute__((used)) void dm36_fm_i2c_scan(void)
{
    fm_i2c_found[0] = 0;
    fm_i2c_found[1] = 0;
    fm_i2c_found[2] = 0;
    fm_i2c_count = 0;
    fm_i2c_abort = 0;
    fm_i2c_ran = 0;

    fm_receiver_enable(true);
    for (uint32_t address = 0x08; address < 0x78; address++) {
        if (i2c2_present((uint8_t)address)) {
            fm_i2c_found[address >> 5] |= 1u << (address & 31);
            fm_i2c_count++;
        }
    }
    fm_receiver_enable(false);
}
