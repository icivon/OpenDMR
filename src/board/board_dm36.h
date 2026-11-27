/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 * DM36 adaptation by BG2LNY
 * Redistribution and use: see LICENSE (BSD-style, non-commercial without written permission).
 *
 * DM-36 board map. Same screen (240x320 ST7789 / I8080), same HR_C7000 SoC
 * and external flashes as the DM-32UV. RF is FD6818B (BK4829, ID 0x4829);
 * DM-32UV is FD6818 (BK4819, ID 0x4819). No GPS, no separate P1/P2 keys
 * (SK1/SK2 are the side keys in this firmware).
 *
 * Start from the DM-32 map and override only what is known to differ. Entries
 * marked TODO(DM36) still carry the DM-32 value: they are the first things to
 * fill in once the radio is on the bench. Keeping them here (instead of in the
 * shared sources) means the DM-32 build is untouched and upstream merges stay
 * clean.
 *
 * How to measure, see docs/dm36-porting.md P3.
 */

#ifndef BOARD_DM36_H
#define BOARD_DM36_H

#include "board_dm32.h"
#include "dm36/bluetooth.h"
#include "keys.h"
#include "trx_driver.h"
#include "dm36/uart2_dm36.h"

/* Keep the inherited pin mux until the DM-36 override is verified against the audio GPIOs. */

/* ---------------- microphone selector ----------------
 * PIN_MIC_MUT (0x2E, GPIOB bit 14) is inherited from the DM-32 map, where 1 sends the
 * mic to the FD6818 (analog FM) and 0 to the HR_C7000 modem (DMR and the other digital
 * modes). Neither route carries audio on the DM-36 with that assignment: FM transmits an
 * unmodulated carrier and every digital mode sends silence while the signalling (DMR ID,
 * slot, colour code, talk group) still arrives. That is the signature of a selector that
 * is inverted on this board, so both modes were driving the *other* chip's input.
 *
 * The stock DM-36 firmware sets pad 46 to 0 in its GPIO init (0x03001C4A0: pins 46 and
 * 47 both to 0), whereas the DM-32-derived init here drives it to 1 - the other level.
 *
 * If a mode still has no audio with this, remove the define: the pin itself is then the
 * wrong one and has to be measured on the board (docs/dm36-porting.md 1.1, item 4/6).
 */
#define BOARD_MIC_MUT_INVERTED 1

/* The mic into the codec (DMR / NXDN / M17 / P25) is loud on this board with the DM-32's 20 dB analog boost: the
 * reports are a signal that is too loud at the other end. One step down (16 dB). The DMR mic gain itself is the
 * "DMR mic" sound option (settings.mic_gain_dmr, 0..20 dB, 16 by default), the FM one "FM mic". */
#define BOARD_MIC_ANALOG_BOOST 0x04

/* REG_AF (0x47), from the stock DM-36 firmware: the FM audio out is 0x6042 (audio source 0, written at 0x0300E952),
 * the mute 0x6040 (bit 1 clear, 0x0306A272). The DM-32's values are 0x6142 (source 1) and 0x6042; on the FD6818B
 * the source 1 is not the demodulated voice - written there the receiver played a loud noise, and 0x6042, thought a
 * mute, never muted (the standby noise, the burst on a channel change). */
#define BOARD_AF_MUTED 0x6040
#define BOARD_AF_FM    0x0
/* The received audio on this board: the FM source 0 value the stock firmware writes (0x6042) left the speaker with
 * noise only, a strong signal and the squelch open. The one word measured to put audio on that pin is the discriminator
 * (0x6943): it is what the digital modes receive, and with the audio switch low it came out of the speaker as the
 * undecoded bursts (the "machine gun" at the top). So the analog modes take it too, and the modem's own FM audio out
 * stays unused. The sound is a flat discriminator (no de-emphasis): it is the link being proved, not the final tone. */
#define BOARD_AF_FM_WORD 0x6943

/* The RadioFoundry DM-36 board map identifies PTA29 as the broadcast tuner enable, active low.
 * Keep it off at boot and assert it before probing the RDA5807A. */
#define BOARD_PIN_FM_ENABLE 0x1D

/* backlight_set_percent() sets/clears IO_DIPLEX0 bit 17, inside the range the stock UART2 routing clears.
 * Re-assert the UART2 pads (bits 13-16; 17 stays with the lamp) after every brightness change. */
#define BOARD_BACKLIGHT_CHANGED() uart2_restore_mux()

/* The microphone selector, level by level. With BOARD_MIC_MUT_INVERTED the analog modes drive 0 and the digital 1;
 * the digital modes' transmissions carry voice (proved with DMR), the FM one carries the breath alone. So the level
 * the digital modes use is the one that reaches a working microphone, and the analog modes take it too: the selector
 * does not separate the two on this board, whatever its DM-32 description says. */
#define BOARD_MIC_SAME_LEVEL_FOR_ANALOG 0

/* The analog receive's starting level (0x48), 0 - 15: the pot sets the real level on the first reading. */
#define BOARD_ANALOG_RX_VOLUME 0

/* The channel knob changes channels; the separate power/volume pot (ADC channel 0) controls the level. */
#define BOARD_KNOB_VOLUME 0

/* The power / volume pot is on ADC channel 0; its full travel measured 0 - 690. */
#define BOARD_VOLUME_POT 1
/* Calibrated mechanical minimum (reads 5-8); scale the remaining travel from true mute to 100%. */
#define BOARD_VOLUME_ZERO_RAW 8

/* The audio switch (0x2F, GPIOB bit 15) is inverted on this board against the DM-32: low is the FD6818's AF output
 * (analog FM, the broadcast receiver's external audio node), high is the baseband (the digital modes' PCM and the
 * beeps). Measured 2026-11-28: held low in every mode (the DM-32 value) the boot melody and every key beep went to the
 * baseband's DAC while the speaker still sat on the FD6818 - a hiss instead of the tone, a burst on every channel
 * change, and the raw discriminator of every digital call on the speaker. */
#define BOARD_AUDIO_SW_INVERTED 1

/* ---------------- microphone selector ----------------
 * PIN_MIC_MUT (0x2E, GPIOB bit 14) is inherited from the DM-32 map, where 1 sends the
 * mic to the FD6818 (analog FM) and 0 to the HR_C7000 modem (DMR and the other digital
 * modes). Neither route carries audio on the DM-36 with that assignment: FM transmits an
 * unmodulated carrier and every digital mode sends silence while the signalling (DMR ID,
 * slot, colour code, talk group) still arrives. That is the signature of a selector that
 * is inverted on this board, so both modes were driving the *other* chip's input.
 *
 * The stock DM-36 firmware sets pad 46 to 0 in its GPIO init (0x03001C4A0: pins 46 and
 * 47 both to 0), whereas the DM-32-derived init here drives it to 1 - the other level.
 *
 * If a mode still has no audio with this, remove the define: the pin itself is then the
 * wrong one and has to be measured on the board (docs/dm36-porting.md 1.1, item 4/6).
 */
#define BOARD_MIC_MUT_INVERTED 1

/* The mic into the codec (DMR / NXDN / M17 / P25) is loud on this board with the DM-32's 20 dB analog boost: the
 * reports are a signal that is too loud at the other end. One step down (16 dB). The DMR mic gain itself is the
 * "DMR mic" sound option (settings.mic_gain_dmr, 0..20 dB, 16 by default), the FM one "FM mic". */
#define BOARD_MIC_ANALOG_BOOST 0x04

/* ---------------- keypad wiring (measured on real hardware, 2026-11-25) ----------------
 * The DM-36 matrix is wired differently: the physical keys sit at other row/column
 * positions than on the DM-32. Translate each measured position to the logical key
 * bit (keys.h / ui.h). Positions not listed keep the DM-32 mapping.
 *
 *   matrix          physical key     logical key
 *     0  (r0c0)     *                KEYS_STAR       (15)
 *     4  (r1c0)     0                KEYS_0          (14)
 *     8  (r2c0)     #                KEYS_HASH       (13)  (was RIGHT; DM36 has no right key)
 *    12  (r3c0)     Menu             KEYS_GREEN      (0)   menu / OK
 *    13  (r3c1)     Up               KEYS_FRONT_UP   (16)
 *    14  (r3c2)     Down             KEYS_FRONT_DOWN (17)
 *    15  (r3c3)     Back             KEYS_RED        (12)
 *
 * 2026-11-26: the physical # key and the number keys are all reported at matrix
 * position 8 on this board (the key-settings screen shows RIGHT for them).
 * Position 8 is mapped to HASH here so the # key works; the number keys still
 * need their own positions measured before they can be mapped correctly.
 */
#undef  BOARD_KEY_INDEX
#define BOARD_KEY_INDEX(index) dm36_key_index(index)
static inline int dm36_key_index(int index)
{
    switch (index) {
    case 0:  return KEYS_STAR;
    case 4:  return KEYS_0;
    case 8:  return KEYS_HASH;
    case 12: return KEYS_GREEN;
    case 13: return KEYS_FRONT_UP;
    case 14: return KEYS_FRONT_DOWN;
    case 15: return KEYS_RED;
    default: return index;
    }
}

/* DM-36 has no LEFT / RIGHT keys. On list-like screens * and # add the DM-32
 * LEFT / RIGHT "change the selected value" roles. Other screens keep their own
 * * / # functions; shared files only apply this hook where DM-32 used LEFT /
 * RIGHT to change a value. */
#define BOARD_IS_EXTRA_VALUE_CHANGE_KEY(key) \
    (((key) == KEYS_STAR) || ((key) == KEYS_HASH))
#define BOARD_EXTRA_VALUE_CHANGE_STEP(key) (((key) == KEYS_HASH) ? 1 : -1)

/* Stock 0x3011cc8/0x301243c: rows 71-75 are driven as GPIO by IO_DIPLEX2
 * bit[15:9] (0xFE00) and columns are GPIOB_EXT bit[20:17] (pins 49-52). */
#undef  BOARD_PIN_KEYPAD_ROW0
#define BOARD_PIN_KEYPAD_ROW0 71
#undef  BOARD_PIN_KEYPAD_ROW4
#define BOARD_PIN_KEYPAD_ROW4 75
#undef  BOARD_KEY_ROWS
#define BOARD_KEY_ROWS        5
#undef  BOARD_KEY_COLUMNS
#define BOARD_KEY_COLUMNS     4
#undef  BOARD_ROWS_AS_GPIO
#define BOARD_ROWS_AS_GPIO    0xFE00UL

/* Side buttons, measured on real hardware 2026-11-26 with the raw GPIO_EXT scan
 * (tools/debug/dm36_keyscan.py, one key at a time):
 *   SK1 = pin 37 (0x25), SK2 = pin 41 (0x29).
 * They are NOT keypad columns here (the columns are pins 49-52), so read them
 * directly instead of through the DM-32 column offset. PTT stays at pin 43:
 * the stock firmware analysis initializes 43, see docs/dm36-stock-firmware-analysis.md.
 */
#undef  BOARD_PIN_SK1
#define BOARD_PIN_SK1         37
#undef  BOARD_PIN_SK2
#define BOARD_PIN_SK2         41

/* ---------------- model identity ---------------- */
#undef  BOARD_NAME
#define BOARD_NAME            "DM-36"
// TODO(DM36): the CPS radio type reported by the stock firmware; 11 is DM-32.
//#undef  BOARD_CPS_RADIO_TYPE
//#define BOARD_CPS_RADIO_TYPE  11

/* ---------------- features ---------------- */
#undef  BOARD_HAS_GPS
#define BOARD_HAS_GPS         0

/* ---------------- the transceiver chip ----------------
 * The DM-36's RF is an FD6818B (BK4829) with its own register values (the DM-36 stock firmware's, see
 * docs/dm36-stock-fd6818-writes.md). Its driver is board/dm36/trx_dm36.c, on the upstream transceiver driver
 * layer (drivers/trx_driver.h): upstream's driver list (drivers/trx.c) is replaced by it, so the DM-36 always
 * uses its own values, whatever the chip's ID reads (the stock firmware never reads the ID either). */
extern trx_driver_t trx_dm36;
#define BOARD_TRX_DRIVER (&trx_dm36)

/* DM-36 audio quirks: the FD6818B AF output shares the speaker node with the
 * baseband beep path; mute it while a prompt plays. Its amplifier also starts
 * slower than the DM-32's.
 *
 * In the digital modes the AF output carries the discriminator to the baseband
 * (0x47 = 0x6943): it must not be written there, a beep would mute the
 * digital receive (the audio out of the FM value) until the next burst. */
#define BOARD_BEEP_PATH_AF_OUT(on, carrier) \
    do { if (is_analog()) { trx_af_out(!(on) && (carrier) && !radio_analog_muted()); } } while (0)
#define BOARD_AMP_START_MS      120

/* The DM-36's calibrated line-out gain is hot (aa65e8b's own measurement): the DAC/amplifier floor rides under
 * the prompts and the digital voice (the regression of 8921047, which removed this and scaled the decoded PCM
 * instead). Back to aa65e8b's 6 dB: the knob still reaches full level through the PCM scaling, the floor drops. */
#define BOARD_RX_DAC_ATTENUATION_DB 6

/* The path settle and the amplifier stop margins, measured on the bench like BOARD_AMP_START_MS. The DM-36's
 * switch and amplifier settle slower (the 120 ms start is the evidence): until measured, give them one step up
 * from the DM-32's 10 / 20 ms to take the edge off the beep's first and last clicks (docs/dm36-porting.md 4.1,
 * the remaining 开头爆音). Re-measure and tune down if the beep's edges are clean with less. */
#define BOARD_PATH_SETTLE_MS    20
#define BOARD_AMP_STOP_MS       40

/* A CPS request that came from the LytLink UART2 link is remembered in bluetooth.c; only that reply is
 * mirrored back, on the same DATA/ADATA channel as the request. Wired CPS replies stay on UART0. */
#undef  BOARD_CPS_REPLY_OUT
#define BOARD_CPS_REPLY_OUT(data, length) \
    do { bluetooth_cps_reply((data), (length)); } while (0)

/*
 * TODO(DM36) - measured values go here. Each group was identified by static
 * analysis as DM-32-specific; any of them can differ on the DM-36.
 *
 *   Keypad    BOARD_PIN_KEY_1/3/4, BOARD_PIN_PTT
 *             -> rows/columns/mask were recovered from the stock scanner above;
 *                the side-button GPIO assignment is still handled separately.
 *
 *   Mux       BOARD_IO_DIPLEX0/1/2, BOARD_GPIO?_DDR/DR, BOARD_IOMGR_REN?
 *             -> copied verbatim from the DM-32 stock GPIO_Init(); recheck if
 *                the keypad rows are no longer LCD_DB0-DB4.
 *
 *   RF        BOARD_PIN_FD6818_SCL/SDA/SCN, BOARD_PIN_PA_* / BOARD_PIN_LNA_*
 *             -> no FD6818 register response means the soft-SPI pins moved.
 *
 *   Cal       src/services/factory_cal.c SEARCH_* / field offsets (not a pin)
 *             -> see docs/dm36-porting.md P1, from the DM-36 flash dump.
 */

#endif
