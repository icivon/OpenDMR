/*
 * Copyright (C) 2026      OpenDM32 contributors
 * Copyright (C) 2026      Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer
 *    in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden. This includes, without limitation,
 *    incorporation in a commercial product or incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
 * ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
 * USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, service: the FM broadcast receiver. From firmware/dh4570_IAP/user/SOURCE/functions/fmRadio.c (the
 * register use and the RDS decoding) and hardware/RDA5807.c (the chip access).
 *
 * The chip is an RDA5807M on a software I2C (SDIO GPIO 0x19, SCLK GPIO 0x1A, the DM-32 pin map of the OpenDM32 forum thread),
 * 16-bit registers through the random access address 0x11 (drivers/rda5807.c); 32.768 kHz crystal, antenna on LNAP,
 * its audio straight to the speaker amplifier (radio.c: the amplifier's broadcast user).
 */

#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "rda5807.h"
#include "radio.h"
#include "radio_hooks.h"
#include "fm_broadcast.h"

// Registers
#define REG_CHIPID  0x00 // read: 0x58xx on an RDA5807 (0 when nothing answers on the bus)
#define REG_CTRL    0x02
#define REG_CHANNEL 0x03
#define REG_VOLUME  0x05
#define REG_STATUS  0x0A
#define REG_RSSI    0x0B
#define REG_RDS_A   0x0C // blocks A - D: 0x0C - 0x0F

// REG_CTRL
#define CTRL_DHIZ       0x8000 // audio outputs driven
#define CTRL_DMUTE      0x4000 // not muted
#define CTRL_SEEKUP     0x0200
#define CTRL_SEEK       0x0100
#define CTRL_RDS_EN     0x0008
#define CTRL_NEW_METHOD 0x0004
#define CTRL_SOFT_RESET 0x0002
#define CTRL_ENABLE     0x0001
#define CTRL_ON         (CTRL_DHIZ | CTRL_RDS_EN | CTRL_NEW_METHOD | CTRL_ENABLE) // 32.768 kHz clock: CLK_MODE 000; NEW_METHOD is required on this chip (removing it loses the voice, only noise)

// REG_CHANNEL: channel in bits 15 - 6, TUNE; band 87 - 108 MHz (00), 100 kHz spacing (00)
#define CHANNEL_SHIFT 6
#define CHANNEL_TUNE  0x0010
// REG_VOLUME: LNAP input (the antenna is there); VOLUME[3:0], 0 - 15, follows the DM-36's volume knob
#define VOLUME_BASE  0x8880
#define VOLUME_VALUE (VOLUME_BASE | 0x0F)
// REG_STATUS
#define STATUS_RDSR 0x8000 // an RDS group is ready
#define STATUS_STC  0x4000 // seek / tune complete
#define STATUS_ST   0x0400 // stereo
#define STATUS_CHAN 0x03FF
// REG_RSSI
#define RSSI_SHIFT   9
#define RSSI_FM_TRUE 0x0100
#define RSSI_BLERB   0x0003 // block B errors (0: none)

#define CRYSTAL_START_MS 500 // datasheet: 0.5 s after enabling, before the volume and the tune
#define AMP_START_MS     75  // the amplifier on before the sound (voice_play.c): no click

#define RDS_GROUP_PS        0 // programme service name
#define RDS_GROUP_TEXT      2 // radio text
#define RDS_VERSION_B       0x0800
#define RDS_CARRIAGE_RETURN 0x0D // end of the radio text
#define RDS_SAME_GROUP_MS   60   // the same blocks again sooner: the group read twice (a group every 88 ms)

static bool is_on = false;
static bool seeking = false;
static uint16_t seek_bits = 0; // CTRL_SEEK and its direction while seeking
static bool muted = false;
#if BOARD_VOLUME_POT
static bool requested_mute = false;
static bool volume_mute = false;
#endif
static uint16_t frequency = 999;
#if BOARD_VOLUME_POT
static uint16_t volume_reg = VOLUME_VALUE; // REG05, with VOLUME[3:0] from the knob
#define FM_VOLUME_WORD volume_reg
#else
#define FM_VOLUME_WORD VOLUME_VALUE
#endif

// RDS name: 4 segments of 2 characters, sent in turn 0, 1, 2, 3; stations scroll text through it. A turn is taken
// when its 4 segments came in order, each the same as in the turn before (block D, the characters, has no error flag
// on the RDA5807M); then the whole name is shown, else the last one stays. A name changing within a turn, a wrong
// character or a lost group spoils that turn only: no name mixing two (counted per segment, they were mixed). The radio
// text shown, and the last character received at each place.
#define RDS_NAME_SEGMENTS 4
#define RDS_NAME_ALL      ((1U << RDS_NAME_SEGMENTS) - 1)

static char rds_name[FM_BROADCAST_RDS_NAME + 1];
static char rds_name_heard[FM_BROADCAST_RDS_NAME]; // each segment as last received
static uint8_t rds_name_got;                       // bit n: segment n came in this turn
static bool rds_name_same;                         // this turn's segments so far as in the turn before
static int rds_name_last_segment = RDS_NAME_SEGMENTS - 1;
static char rds_text[FM_BROADCAST_RDS_TEXT + 1];
static char rds_text_candidate[FM_BROADCAST_RDS_TEXT];
static int rds_text_ab = -1;
static uint16_t rds_last_blocks[4];
static TickType_t rds_last_tick;

/* The chip */

static bool chip_write(uint8_t reg, uint16_t value)
{
    return rda5807_write(reg, value);
}

static bool chip_read(uint8_t reg, uint16_t *value)
{
    *value = 0;
    return rda5807_read(reg, value);
}

static void chip_wait_crystal(void)
{
    vTaskDelay(pdMS_TO_TICKS(CRYSTAL_START_MS)); // the caller is the UI task
}

static void audio_amplifier(bool on)
{
    radio_broadcast_amp(on);
}

#ifdef BOARD_PIN_FM_ENABLE
static void fm_receiver_enable(bool on)
{
    gpio_output(BOARD_PIN_FM_ENABLE, !on);
}
#endif

/* RDS */

static void rds_clear(void)
{
    memset(rds_name, 0, sizeof(rds_name));
    memset(rds_name_heard, 0, sizeof(rds_name_heard));
    rds_name_got = 0;
    rds_name_same = false;
    rds_name_last_segment = RDS_NAME_SEGMENTS - 1;
    memset(rds_text, 0, sizeof(rds_text));
    memset(rds_text_candidate, 0, sizeof(rds_text_candidate));
    rds_text_ab = -1;
}

static uint8_t rds_char(uint8_t c)
{
    return ((c < 0x20) || (c > 0x7E)) ? ' ' : c; // RDS characters outside ASCII: not drawn
}

// A name segment; true when a new name is shown
static bool rds_name_segment(int segment, uint8_t c1, uint8_t c2)
{
    char *heard = &rds_name_heard[segment * 2];
    char c[2] = {(char)rds_char(c1), (char)rds_char(c2)};
    bool turn_done;

    if (segment <= rds_name_last_segment) { // a new turn
        rds_name_got = 0;
        rds_name_same = true;
    }
    if (segment != (rds_name_last_segment + 1) % RDS_NAME_SEGMENTS) {
        rds_name_same = false; // a segment lost
    }
    rds_name_last_segment = segment;
    if (memcmp(heard, c, 2) != 0) {
        rds_name_same = false;
        memcpy(heard, c, 2);
    }
    rds_name_got |= (uint8_t)(1U << segment);

    turn_done = (segment == (RDS_NAME_SEGMENTS - 1));
    if (!turn_done || !rds_name_same || (rds_name_got != RDS_NAME_ALL) ||
        (memcmp(rds_name, rds_name_heard, FM_BROADCAST_RDS_NAME) == 0)) {
        return false;
    }
    memcpy(rds_name, rds_name_heard, FM_BROADCAST_RDS_NAME);
    return true;
}

// Puts a received radio text character at its place: an empty place shows it at once, a shown one changes when the new
// character comes twice; true when the text shown changed
static bool rds_put(char *shown, char *candidate, int at, uint8_t c)
{
    if (c == RDS_CARRIAGE_RETURN) {
        bool changed = (shown[at] != 0);

        shown[at] = 0;
        return changed;
    }
    c = rds_char(c);
    if ((shown[at] == 0) || ((candidate[at] == c) && (shown[at] != c))) {
        bool changed = (shown[at] != c);

        shown[at] = (char)c;
        candidate[at] = (char)c;
        return changed;
    }
    candidate[at] = (char)c;
    return false;
}

bool fm_broadcast_poll_rds(void)
{
    uint16_t status = 0;
    uint16_t errors = 0;
    uint16_t block[4];
    bool changed = false;

    if (!is_on || seeking || !chip_read(REG_STATUS, &status) || ((status & STATUS_RDSR) == 0)) {
        return false;
    }
    // a read that failed on the I2C bus (#320): the group dropped, not taken with that block 0
    if (!chip_read(REG_RSSI, &errors)) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (!chip_read(REG_RDS_A + i, &block[i])) {
            return false;
        }
    }
    if (errors & RSSI_BLERB) {
        return false; // the group type is not certain
    }

    TickType_t now = xTaskGetTickCount();

    if ((memcmp(block, rds_last_blocks, sizeof(block)) == 0) && ((now - rds_last_tick) < pdMS_TO_TICKS(RDS_SAME_GROUP_MS))) {
        return false; // the group just read: not a second reception
    }
    memcpy(rds_last_blocks, block, sizeof(block));
    rds_last_tick = now;

    uint8_t group = block[1] >> 12;

    if (group == RDS_GROUP_PS) {
        changed |= rds_name_segment(block[1] & 0x03, block[3] >> 8, block[3] & 0xFF); // 2 characters in block D
    } else if (group == RDS_GROUP_TEXT) {
        int ab = (block[1] >> 4) & 1;
        int segment = block[1] & 0x0F;

        if (ab != rds_text_ab) { // a new text
            changed = (rds_text[0] != 0);
            memset(rds_text, 0, sizeof(rds_text));
            memset(rds_text_candidate, 0, sizeof(rds_text_candidate));
            rds_text_ab = ab;
        }
        if (block[1] & RDS_VERSION_B) { // 2 characters in block D
            changed |= rds_put(rds_text, rds_text_candidate, segment * 2, block[3] >> 8);
            changed |= rds_put(rds_text, rds_text_candidate, (segment * 2) + 1, block[3] & 0xFF);
        } else { // 4 in blocks C and D
            changed |= rds_put(rds_text, rds_text_candidate, segment * 4, block[2] >> 8);
            changed |= rds_put(rds_text, rds_text_candidate, (segment * 4) + 1, block[2] & 0xFF);
            changed |= rds_put(rds_text, rds_text_candidate, (segment * 4) + 2, block[3] >> 8);
            changed |= rds_put(rds_text, rds_text_candidate, (segment * 4) + 3, block[3] & 0xFF);
        }
    }
    return changed;
}

const char *fm_broadcast_rds_name(void)
{
    return rds_name;
}

const char *fm_broadcast_rds_text(void)
{
    return rds_text;
}

/* Receiver */

static uint16_t ctrl(void)
{
    return CTRL_ON | (muted ? 0 : CTRL_DMUTE);
}

void fm_broadcast_mute(bool mute)
{
#if BOARD_VOLUME_POT
    requested_mute = mute;
    mute = requested_mute || volume_mute;
#endif
    if (is_on && (mute != muted)) {
        uint16_t control = CTRL_ON | (mute ? 0 : CTRL_DMUTE) | (seeking ? seek_bits : 0);

        if (chip_write(REG_CTRL, control)) {
            muted = mute;
        }
    }
}

#if BOARD_VOLUME_POT
void fm_broadcast_set_volume(uint8_t percent)
{
#if defined(BOARD_DM36)
    // The RDA5807 has only a 4-bit volume (0-15). A linear percent map left the low/middle of the knob at
    // level 1-2 (barely audible, unlike the analog receive path's wide 0x48 gain). A square-root curve lifts the
    // low and middle of the knob (10% -> 5, 5% -> 3) while 100% stays at the chip's maximum 15.
    uint8_t level;

    if (percent == 0) {
        level = 0;
    } else if (percent >= 100) {
        level = 15;
    } else {
        uint32_t x = (uint32_t)percent * 100u;
        uint32_t r = 0;
        uint32_t b = 1u << 14;

        while (b > x) {
            b >>= 2;
        }
        while (b) {
            if (x >= r + b) {
                x -= r + b;
                r = (r >> 1) + b;
            } else {
                r >>= 1;
            }
            b >>= 2;
        }
        level = (uint8_t)(((r * 15u) + 50u) / 100u);
        if (level > 15) {
            level = 15;
        }
    }
#else
    uint8_t level = (uint8_t)((((uint16_t)percent * 15u) + 50u) / 100u);

    if (level > 15) {
        level = 15;
    }
#endif
    volume_mute = (level == 0); // the chip's minimum setting is still audible; treat that quantized range as mute
    uint16_t next = VOLUME_BASE | level;

    if (!is_on || (next != volume_reg && chip_write(REG_VOLUME, next))) {
        volume_reg = next;
    }
    if (is_on && (volume_mute || next == volume_reg)) {
        fm_broadcast_mute(requested_mute);
    }
}
#endif

static bool tune(uint16_t to);

bool fm_broadcast_start(uint16_t start_frequency)
{
#ifdef BOARD_PIN_FM_ENABLE
    fm_receiver_enable(true);
#if defined(BOARD_DM36)
    vTaskDelay(pdMS_TO_TICKS(10)); // let the receiver settle before the first bus access
#endif
#endif
#if defined(BOARD_DM36)
    uint16_t status;

    // Sequential reads start at STATUS. Only the address ACK is a presence check, not a CHIPID.
    if (!chip_read(REG_STATUS, &status)) {
        goto fail;
    }
#endif
    muted = true; // until the amplifier has started
    if (!chip_write(REG_CTRL, CTRL_SOFT_RESET) || !chip_write(REG_CTRL, ctrl())) {
        goto fail;
    }
#if defined(BOARD_DM36)
    // Full 0x02-0x07 init as the stock firmware (rda5807.c carries 0x06=0x4000, 0x07=0x56C6): the RDA5807A needs
    // the 0x06/0x07 words this driver used to leave out, or a tune never takes effect (registers read back 0).
    if (!chip_write(0x07, 0x56C6)) {
        goto fail;
    }
#endif
    chip_wait_crystal();
    seeking = false;
    if (!chip_write(REG_VOLUME, FM_VOLUME_WORD) || !tune(start_frequency)) {
        chip_write(REG_CTRL, 0);
        goto fail;
    }
    is_on = true;
    fm_broadcast_pause(false);
    return true;

fail:
#ifdef BOARD_PIN_FM_ENABLE
    fm_receiver_enable(false);
#endif
    return false;
}

// The amplifier on, then the sound; the sound off, then the amplifier (the caller sets the squelch's mute after)
void fm_broadcast_pause(bool pause)
{
    if (!is_on) {
        return;
    }
    if (pause) {
        fm_broadcast_mute(true);
        audio_amplifier(false);
    } else {
        audio_amplifier(true);
        vTaskDelay(pdMS_TO_TICKS(AMP_START_MS));
        fm_broadcast_mute(false);
    }
}

void fm_broadcast_stop(void)
{
    if (is_on) {
        fm_broadcast_mute(true);
        audio_amplifier(false);
        chip_write(REG_CTRL, 0x0000); // powered down
        is_on = false;
        seeking = false;
    }
#ifdef BOARD_PIN_FM_ENABLE
    fm_receiver_enable(false);
#endif
}

bool fm_broadcast_is_on(void)
{
    return is_on;
}

static bool tune(uint16_t to)
{
    if (to < FM_BROADCAST_FREQ_MIN) {
        to = FM_BROADCAST_FREQ_MAX;
    } else if (to > FM_BROADCAST_FREQ_MAX) {
        to = FM_BROADCAST_FREQ_MIN;
    }
    if (seeking) {
        if (!chip_write(REG_CTRL, ctrl())) {
            return false;
        }
        seeking = false;
    }
    if (!chip_write(REG_CHANNEL, ((to - FM_BROADCAST_FREQ_MIN) << CHANNEL_SHIFT) | CHANNEL_TUNE)) {
        return false;
    }
    frequency = to;
    rds_clear();
    return true;
}

void fm_broadcast_tune(uint16_t to)
{
    tune(to);
}

void fm_broadcast_seek(bool up)
{
    seek_bits = CTRL_SEEK | (up ? CTRL_SEEKUP : 0);
    chip_write(REG_CTRL, ctrl() | seek_bits); // the chip wraps at the band edges
    seeking = true;
    rds_clear();
}

void fm_broadcast_get_status(fm_broadcast_status_t *status)
{
    uint16_t chip_status = 0;
    uint16_t rssi = 0;
    bool read = chip_read(REG_STATUS, &chip_status);

    chip_read(REG_RSSI, &rssi);

    if (seeking) {
        if (!read) {
            seeking = false; // no chip: the seek never ends otherwise
        } else {
            frequency = FM_BROADCAST_FREQ_MIN + (chip_status & STATUS_CHAN); // follows the seek, kept at its end
            if (chip_status & STATUS_STC) {
                chip_write(REG_CTRL, ctrl());
                seeking = false;
            }
        }
    }

    status->frequency = frequency;
    status->rssi = rssi >> RSSI_SHIFT;
    status->station = ((rssi & RSSI_FM_TRUE) != 0);
    status->stereo = ((chip_status & STATUS_ST) != 0);
    status->seeking = seeking;
}
