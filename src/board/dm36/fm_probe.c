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
 *     py tools/debug/dm32dbg.py mr fm_probe_skipped_low 1 --width 4
 *                                                             -> pairs never tested: the lines stayed low
 *
 *     py tools/debug/dm32dbg.py call dm36_fm_mux_sweep          -> bench only, see the sweep section
 *     py tools/debug/dm32dbg.py mr fm_mux_sweep_done 1 --width 4
 *     py tools/debug/dm32dbg.py mr fm_mux_hits 384 --width 4    -> (DIPLEX reg << 5) | bit, 32 words per register
 *
 * addr is the 8-bit write address: 0x22 (default, random access), 0x20 (sequential) or 0x33; the fixed pair
 * (SCLK 0x1A, SDIO 0x19) is always tried at all three, the CHIP_ID address bit follows the crystal strap.
 */

#include "hw.h"
#include "hal.h"

#define HALF_BIT_US       20 // about 25 kHz: slow enough that a loaded line has settled before it is sampled
#define ADDRESS_RANDOM    0x22
#define ADDRESS_SEQ       0x20
#define ADDRESS_CHIP_ID   0x33 // the CHIP_ID address bit follows the crystal strap: 0x22, 0x20 and 0x33 cover it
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
volatile uint32_t fm_probe_skipped_low; // pairs never tested: the lines stayed low (skipped, not "no answer")

// Pads that belong to something else on this board. They are never driven: PTT would key the transmitter, the keypad
// rows and columns (driven/sensed in turn) would look like a press, and the power-key sense would switch the radio off.
static const uint8_t excluded[] = {
    16,                 // 0x10 PWR_SWCHECK
    BOARD_PIN_PWR_SW,   // 0x11 the power latch, driven high to stay on: even a short low can switch the radio off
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

// A pad the firmware already drives: its DDR/DR say nothing about the pad, so the test takes it over for its
// three half-bit periods and puts both registers back. The FM pair (0x19/0x1A) is exactly such a pair: the
// inherited GPIOA_DDR marks it output at boot, and skipping it hid the known bus from every earlier scan.
static bool pin_can_drive_takeover(uint32_t pin)
{
    uint32_t ddr = GPIO_DDR(pin);
    uint32_t dr = GPIO_DR(pin);
    bool ok;

    ok = pin_can_drive(pin);

    GPIO_DDR(pin) = ddr;
    GPIO_DR(pin) = dr;
    return ok;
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
        bool driven = (GPIO_DDR(pin) & GPIO_BIT(pin)) != 0;

        if (is_excluded(pin)) {
            continue;
        }
        // Driven pads outside GPIOA are left alone: their level says nothing and changing them would disturb
        // whatever they control. Inside GPIOA the FM pair lives, so a driven pad there is taken over and restored.
        if (driven && pin >= 32) {
            continue;
        }
        pullup_set(pin, true);
        if (driven ? pin_can_drive_takeover(pin) : pin_can_drive(pin)) {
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
    // Counted, not silent: "skipped" is a different answer from "tested, no device".
    if (!line_read(sda) || !line_read(sclk)) {
        fm_probe_skipped_low++;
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

// The known pair at every chip-id address: which one carries the CHIP_ID follows the crystal strap, so a chip
// wired with the strap high answers at 0x20 or 0x33 while 0x22 NACKs.
static void probe_fixed_pair(void)
{
    static const uint8_t addrs[] = {ADDRESS_RANDOM, ADDRESS_SEQ, ADDRESS_CHIP_ID};

    for (uint32_t i = 0; i < sizeof(addrs) / sizeof(addrs[0]); i++) {
        probe_pair(BOARD_PIN_FM_SCLK, BOARD_PIN_FM_SDIO, addrs[i]);
    }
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
    fm_probe_skipped_low = 0;

    fm_receiver_enable(true);
    dm36_fm_selftest();

    if (address == 0) {
        address = ADDRESS_RANDOM;
    }

    if (sclk == 0 || sclk == BOARD_PIN_FM_SCLK) {
        probe_fixed_pair();
        if (address != ADDRESS_RANDOM && address != ADDRESS_SEQ && address != ADDRESS_CHIP_ID) {
            probe_pair(BOARD_PIN_FM_SCLK, BOARD_PIN_FM_SDIO, (uint8_t)address);
        }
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

/* ---------------- the pin mux sweep ----------------
 * BENCH ONLY, on an idle radio: this flips every bit of IO_DIPLEX0/1/2 in turn, which can disturb the LCD, the
 * keypad rows and the audio path for the length of one chip-id read (a few ms). Each write is restored to the
 * register's original value before the next bit, so the risk window of any one pad function is that single read.
 *
 * The fixed pair (SCLK 0x1A, SDIO 0x19) answers under the inherited DM-32 mux. If the RDA5807 needs some other
 * DIPLEX bit set (or cleared) to reach the GPIO block, this finds the bit without any datasheet: a hit word per
 * (register, bit) — bit 8: ACK with the bit set, bit 0: ACK with the bit cleared, bits 15/7: a valid 0x58xx chip
 * id read in that state. FM_ENABLE stays asserted for the whole sweep; the three registers are recorded after it.
 *
 *     py tools/debug/dm32dbg.py call dm36_fm_mux_sweep
 *     py tools/debug/dm32dbg.py mr fm_mux_sweep_done 1 --width 4   -> 1 when the sweep has finished
 *     py tools/debug/dm32dbg.py mr fm_mux_hits 384 --width 4       -> index = (register << 5) | bit
 *     py tools/debug/dm32dbg.py mr fm_mux_acked 1 --width 4        -> bits whose states got any ACK
 *     py tools/debug/dm32dbg.py mr fm_mux_skipped_low 1 --width 4  -> states where the lines never rose
 *     py tools/debug/dm32dbg.py mr fm_mux_diplex 3 --width 4       -> IO_DIPLEX0/1/2 after the sweep
 */
#define MUX_REG_COUNT 3

volatile uint32_t fm_mux_sweep_done;
uint32_t fm_mux_hits[PIN_COUNT]; // (register << 5) | bit: 0x0101 = ACK both ways, 0x8080 = chip id both ways
uint32_t fm_mux_acked;
uint32_t fm_mux_skipped_low;
uint32_t fm_mux_diplex[MUX_REG_COUNT];

static volatile uint32_t *mux_reg(uint32_t index)
{
    return (index == 0) ? &IO_DIPLEX0 : ((index == 1) ? &IO_DIPLEX1 : &IO_DIPLEX2);
}

// One chip-id read on the fixed pair at every chip-id address; 0xFFFF: nothing answered.
static uint16_t fm_id_read(void)
{
    static const uint8_t addrs[] = {ADDRESS_RANDOM, ADDRESS_SEQ, ADDRESS_CHIP_ID};
    uint16_t id;

    pullup_set(BOARD_PIN_FM_SCLK, true);
    pullup_set(BOARD_PIN_FM_SDIO, true);
    gpio_input(BOARD_PIN_FM_SCLK);
    gpio_input(BOARD_PIN_FM_SDIO);
    delay_us(HALF_BIT_US * 4);

    if (!line_read(BOARD_PIN_FM_SDIO) || !line_read(BOARD_PIN_FM_SCLK)) {
        fm_mux_skipped_low++;
        return 0xFFFF;
    }
    for (uint32_t i = 0; i < sizeof(addrs) / sizeof(addrs[0]); i++) {
        if (read_register(BOARD_PIN_FM_SCLK, BOARD_PIN_FM_SDIO, addrs[i], REG_CHIP_ID, &id)) {
            return id;
        }
    }
    return 0xFFFF;
}

// The hit-word contribution of one mux state: an ACK sets bit 8 (bit set) / bit 0 (bit cleared), a chip id its
// high byte too.
static uint32_t fm_mux_state_probe(bool set)
{
    uint16_t id = fm_id_read();
    uint32_t word;

    if (id == 0xFFFF) {
        return 0;
    }
    word = set ? 0x0100 : 0x0001;
    if ((id >> 8) == CHIP_ID_HIGH) {
        word |= set ? 0x8000 : 0x0080;
    }
    return word;
}

// Kept in the image by -Wl,--undefined=dm36_fm_mux_sweep (Makefile): only the debug link calls it.
__attribute__((used)) void dm36_fm_mux_sweep(void)
{
    fm_mux_sweep_done = 0;
    fm_mux_acked = 0;
    fm_mux_skipped_low = 0;
    for (uint32_t i = 0; i < PIN_COUNT; i++) {
        fm_mux_hits[i] = 0;
    }

    fm_receiver_enable(true);

    for (uint32_t r = 0; r < MUX_REG_COUNT; r++) {
        volatile uint32_t *reg = mux_reg(r);
        uint32_t original;

        original = *reg;
        for (uint32_t bit = 0; bit < 32; bit++) {
            uint32_t word = 0;

            *reg = original | BITSET(bit);
            word |= fm_mux_state_probe(true);
            *reg = original & ~BITSET(bit);
            word |= fm_mux_state_probe(false);
            *reg = original;

            fm_mux_hits[(r << 5) | bit] = word;
            if (word != 0) {
                fm_mux_acked++;
            }
        }
    }

    for (uint32_t r = 0; r < MUX_REG_COUNT; r++) {
        fm_mux_diplex[r] = *mux_reg(r);
    }
    fm_receiver_enable(false);
    fm_mux_sweep_done = 1;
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
