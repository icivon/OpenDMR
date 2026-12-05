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
 * OpenDMR, service: the radio, receive (radio_internal.h). After OpenDM32 functions/trx.c (trxSetModeAndBandwidth(),
 * trxSetFrequency(), trxActivateRx(), trxCheckAnalogSquelch()) and hardware/radioHardwareInterface.c (radioSetRx(),
 * radioAudioAmp(), radioReadRSSIAndNoiseFromRam()), DM32 branches: the channel set up, the FM / AM / SSB squelch, the
 * DMR signal, the S meter, the receive beeps, the audio switch and amplifier, the scan's readings. The squelch runs
 * from RAM, from when the FM audio went through the baseband (audio switch low) and bus activity was heard in it.
 */

#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "leds.h"
#include "trx.h"
#include "modem.h"
#include "settings.h"
#include "factory_cal.h"
#include "ui.h"
#include "sound.h"
#include "codeplug.h"
#include "dmr.h"
#include "p25_radio.h"
#include "nxdn_radio.h"
#include "m17_radio.h"
#include "ysf_radio.h"
#include "dstar_radio.h"
#include "dmr_soft.h"
#include "radio_internal.h"

#define TUNE_SETTLE_MS 20 // after a channel change the FD6818 noise reading is low a moment: no squelch opening
#define SCAN_SETTLE_MS 10 // scanning a digital channel: the signal read only from this long after the retune

#define SQUELCH_MAX        70
#define SQUELCH_STEP       3
#define SQUELCH_HYSTERESIS 3
#define SQUELCH_OPEN       256 // over any noise reading: always open
#define RSSI_SQUELCH_MIN_DBM (-128)
#define RSSI_SQUELCH_STEP    3
#define CSS_HOLD           6 // checks a receive tone may be missing before the speaker closes
// AM and SSB: how long the signal stays under the closing level before the squelch closes. The RSSI follows the
// modulation: AM's envelope dips on deep modulation and fades, SSB has no carrier and drops to the noise between words
#define SQUELCH_HOLD_AM_MS  200
#define SQUELCH_HOLD_SSB_MS 500
#define SIGNAL_SAMPLES     10
#define SIGNAL_MOVE        2 // the shown signal follows the average when it moved this much
#define SIGNAL_REDRAW_MS   500 // receiving: a UI_DATA_SIGNAL at least this often, the signal moved or not (#344)
#define RX_END_BEEP_MS     150 // the carrier end beep waits this long, a new carrier in it cancels both
#define BEEP_RX_CARRIER    0x04 // settings.beep_options

// Receive
// Scanning a digital channel: the strongest reading since the retune (SCAN_SETTLE_MS on), and how many were taken
static volatile uint8_t scan_peak;
static volatile uint16_t scan_samples;
static TickType_t scan_settled_at;
static TickType_t settled_at;           // after a channel change, the squelch may open from then on
static uint8_t css_missing = 0;
static uint8_t signal_low = 0; // AM, SSB: checks in a row the signal was under the closing level
static bool rx_end_beep = false; // the carrier end beep is waiting
static TickType_t rx_end_beep_at;
static volatile uint8_t signal_raw = 0;
static volatile uint8_t noise_raw = 255;
static uint8_t samples[SIGNAL_SAMPLES];
static uint8_t sample_index = 0;
static bool samples_empty = true; // tuned: the next reading fills them all
static volatile uint8_t signal_shown = 0;
static TickType_t last_signal_post; // the UI's redraw of the meter is rate-limited

/* Channel facts */

// FM: transmits, has the noise squelch and the tones
bool is_fm(void)
{
    return rs.has_channel && (rs.channel.mode == CODEPLUG_MODE_FM);
}

// FM, AM, USB, LSB: the FD6818 demodulates, the speaker from its audio output
bool is_analog(void)
{
    return rs.has_channel && codeplug_mode_is_analog(rs.channel.mode);
}

static trx_demod_t demod_of(uint8_t mode)
{
    return (mode == CODEPLUG_MODE_AM) ? TRX_DEMOD_AM
                                      : (codeplug_mode_is_ssb(mode) ? TRX_DEMOD_SSB : TRX_DEMOD_FM);
}

bool is_wide(void)
{
    return is_fm() && ((rs.channel.flag4 & FLAG4_WIDE) != 0);
}

int radio_band_of(uint32_t frequency)
{
    return (frequency >= UHF_FROM) ? 2 : ((frequency >= B220_FROM) ? 1 : 0);
}

// The noise level the squelch opens under (trxCheckAnalogSquelch()); level 1 (0 %): open whatever the noise, as on
// most radios (the noise reading is 8 bits, so it never reaches the level and the hysteresis over it)
static int squelch_level(void)
{
    int level = (rs.channel.sql != 0) ? rs.channel.sql : settings.squelch_defaults[radio_band_of(rs.channel.rx_freq)];

    if (level <= 1) {
        return SQUELCH_OPEN;
    }
    return SQUELCH_MAX - ((level - 1) * SQUELCH_STEP);
}

// A carrier by the noise against the squelch level, without the squelch's side effects (the speaker, the LED, the
// beeps): the beacon's busy check on its own frequency. A fully open squelch (level 1) can't tell: free
bool rx_noise_busy(void)
{
    uint8_t signal;
    uint8_t noise;
    int level = squelch_level();

    trx_read_signal(&signal, &noise);
    return (level < SQUELCH_OPEN) && (noise < level);
}

// AM and SSB: the FM noise reading means nothing there, the squelch is on the signal (raw RSSI, 1 dB a step): level 1
// (0 %) always open, then from -128 dBm up by 3 dB a level (-71 dBm at 100 %). 0: open.
static int RAM_CODE rssi_squelch_level(void)
{
    int level = (rs.channel.sql != 0) ? rs.channel.sql : settings.squelch_defaults[radio_band_of(rs.channel.rx_freq)];

    if (level <= 1) {
        return 0;
    }
    return RSSI_SQUELCH_MIN_DBM + ((level - 2) * RSSI_SQUELCH_STEP) + ((rs.channel.rx_freq >= UHF_FROM) ? 167 : 177);
}

/* Pins */

void lna(bool on, uint32_t frequency)
{
    gpio_output(PIN_LNA_VHF, on && (frequency < UHF_FROM));
    gpio_output(PIN_LNA_UHF, on && (frequency >= UHF_FROM));
}

// The speaker amplifier: on for the received audio or for a beep (sound.c), off when neither needs it. The audio
// switch: high in FM (the speaker from the FD6818), low during a beep (the beeps come from the baseband's DAC; with the
// switch high they don't reach the speaker). The FM broadcast receiver is on the switch's FD6818 side too: on a
// digital channel the switch is high for it (radio_broadcast_amp())
static volatile bool beep_path = false; // the audio switch to the baseband for a beep
static volatile bool audio_sw_fm = false;
static volatile bool audio_sw_broadcast = false;
// The volume knob's level: the analog receive level (0x48) and, through modem_set_rx_volume(), the digital modes' PCM
// scaling (a percentage, 0 - 100, on the DM-36; 0 - 15 elsewhere). The knob sets it, the mode-independent way.
static volatile uint8_t rx_vol_target;
// Once the knob has reported its position the analog setup must not overwrite 0x48 with the factory value: that put
// the volume back to the calibration (13) at every channel change (2026-11-28).
static volatile bool rx_vol_set;

static void RAM_CODE audio_amp(bool on);

static void RAM_CODE audio_amp_update(void)
{
#if BOARD_VOLUME_POT
    bool receive = rs.audio_needs_amp && (!rx_vol_set || (rx_vol_target != 0));
#else
    bool receive = rs.audio_needs_amp;
#endif

    gpio_output(PIN_AUDIO_AMP,
                PIN_AUDIO_AMP_LEVEL(receive || rs.beep_needs_amp || rs.broadcast_needs_amp));
}

// The analog receive level (0x48) takes 0 - 15: the DM-36's percentage quantises to it, the PCM scaling keeps it
static uint8_t analog_level(uint8_t level)
{
#if BOARD_VOLUME_POT
    return (uint8_t)(((uint16_t)level * 15u + 50u) / 100u);
#else
    return level;
#endif
}

#if BOARD_VOLUME_POT
// 0x48's DAC at 0 still passes the discriminator (2026-11-29): at volume 0 the AF output (0x47) is held muted as
// well, wherever it would be switched on - the squelch opening, the end of a prompt
bool radio_analog_muted(void)
{
    return rx_vol_set && (rx_vol_target == 0);
}

// The FM noise reading at the squelch edge moves by several counts from one check to the next (25 ms): a state has
// to hold for two checks before it flips, or the squelch, the LED and the screen flickered with nothing on the air
#define SQUELCH_FLAP 2
static uint8_t squelch_low;  // checks in a row under the opening level
static uint8_t squelch_high; // checks in a row over the closing level
#endif

static void apply_knob_volume(uint8_t level)
{
    rx_vol_set = true;
#if BOARD_VOLUME_POT
    // The stock DM-36 firmware never writes FD6818 0x48 for the volume knob: its 0x48 writes are the init table
    // (0xB386) and the fixed DMR discriminator level (0xB2F5). In a digital channel 0x48 is an RF/demodulator
    // parameter, not a volume, so the knob must not overwrite it. trx_set_fm() reapplies the cached level on the
    // next analog channel (2026-11-30).
    if (is_analog()) {
        trx_set_volume(analog_level(level));
    }
#else
    trx_set_volume(analog_level(level));
#endif
    modem_set_rx_volume(level);
#if BOARD_VOLUME_POT
    // Volume 0 while the squelch is open: neither the AF output nor the amplifier stays on, and both come back with
    // the level. 0x6040 alone still lets the discriminator through (2026-11-28)
    if (rs.has_carrier) {
        trx_af_out(!beep_path && !radio_analog_muted());
        audio_amp(!radio_analog_muted());
    }
    // Digital PCM is scaled to zero at level 0, but its DAC/amp noise remains unless the receive amp is gated too.
    // Prompts keep their independent amp request, so key and boot beeps still work at volume 0.
    audio_amp_update();
#endif
}

static void audio_switch(void)
{
    bool fd6818 = (audio_sw_fm || audio_sw_broadcast) && !beep_path; // the speaker on the FD6818's AF output

    gpio_output(PIN_AUDIO_SW, PIN_AUDIO_SW_FD6818(fd6818));
}

static void RAM_CODE audio_amp(bool on)
{
    taskENTER_CRITICAL();
    rs.audio_needs_amp = on;
    audio_amp_update();
    taskEXIT_CRITICAL();
}

/* Receive */

#if BOARD_VOLUME_POT
// The reading the UI was last told about (post_signal()): a change has to reach the screen even when the next one
// arrives while the post throttle's window is still busy (2026-11-28)
static int posted_signal_dbm = 0x7FFFFFFF;
// When the meter last read the receiver: with the power saving's receiver off, or the engine away, nothing updates the
// average and the screen kept the level of the last call (2026-11-28)
static TickType_t last_sample_at;
#endif

void RAM_CODE post_signal(void)
{
    ui_event_t ev = {.type = UI_EVENT_DATA, .what = UI_DATA_SIGNAL};

#if BOARD_VOLUME_POT
    int dbm = radio_signal_dbm();

    // Only a post the UI took counts as told: a dropped one (the queue full) left the reading marked as posted, so
    // nothing compared it again and the meter stayed at the old level for good (2026-11-28)
    if (ui_post(&ev)) {
        posted_signal_dbm = dbm;
    }
#else
    ui_post(&ev);
#endif
}

void squelch_close(void)
{
    audio_amp(false);
    trx_af_out(false);
    leds_green(false);
#if BOARD_VOLUME_POT
    if (rs.has_carrier || rs.speaker_open) {
        rs.has_carrier = false;
        rs.speaker_open = false;
    }
    // Always, even when the squelch was already shut: the meter and the receive indicator have to go back to idle, and
    // a reading that stopped moving (no post) left the screen looking like the transmission was still on (2026-11-28)
    post_signal();
#else
    if (rs.has_carrier || rs.speaker_open) {
        rs.has_carrier = false;
        rs.speaker_open = false;
        post_signal();
    }
#endif
    css_missing = 0;
    signal_low = 0;
#if BOARD_VOLUME_POT
    squelch_low = 0;
    squelch_high = 0;
#endif
}

// The speaker off for a transmission started by the DMR engine (radio_dmr_tx_on()): that path never went through
// squelch_close(), so an amplifier left on by the call before stayed on - the transmit bursts came out of the radio's
// own speaker as a loud noise while the other end received the voice fine
void radio_tx_audio_off(void)
{
    audio_amp(false);
    modem_fm_audio(false);
}

// The squelch may open from ms on (the FD6818's noise reading is low a moment after it is set up)
void rx_settle(uint32_t ms)
{
    settled_at = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
}

// Receive on the channel: radioSetRx(), radioSetFrequency(), radioSetIF()
void receive_on(void)
{
    bool wide = is_wide();

    modem_pa_drive(0);
    gpio_output(PIN_PA_VHF, false);
    gpio_output(PIN_PA_UHF, false);
    lna(true, rs.channel.rx_freq);
    trx_receive(wide);
    if (is_analog()) {
        modem_fm_receive(wide, factory_cal_rx_dac_gain());
    }
    trx_set_frequency(rs.channel.rx_freq, wide);
    trx_receive(wide);
    trx_set_rx_tone(is_fm() ? rs.channel.rx_tone : CODEPLUG_CSS_NONE);
}

// The channel asked for (radio_set_channel())
void apply_channel(void)
{
    static codeplug_channel_t next; // not on the radio task's stack
    bool valid;

    taskENTER_CRITICAL();
    memcpy(&next, &rs.requested, sizeof(next));
    valid = rs.has_requested;
    rs.has_new_channel = false;
    taskEXIT_CRITICAL();
    tune_channel(&next, valid);
}

#define RETUNE_ONLY_MAX 5000 // 50 kHz (10 Hz units): farther, the whole set up (another band's LNA, calibration)

// The same channel but its frequencies, a little apart (the satellites' Doppler correction, the VFO tuned)
static bool only_retuned(const codeplug_channel_t *next)
{
    static codeplug_channel_t moved; // not on the radio task's stack
    int32_t apart = (int32_t)(next->rx_freq - rs.channel.rx_freq);

    if ((apart > RETUNE_ONLY_MAX) || (apart < -RETUNE_ONLY_MAX)) {
        return false;
    }
    memcpy(&moved, &rs.channel, sizeof(moved));
    moved.rx_freq = next->rx_freq;
    moved.tx_freq = next->tx_freq;
    return memcmp(&moved, next, sizeof(moved)) == 0;
}

void p25_follow_apply(void)
{
    uint32_t frequency;
    uint32_t generation;
    taskENTER_CRITICAL();
    if (!rs.p25_follow_pending) {
        taskEXIT_CRITICAL();
        return;
    }
    frequency = rs.p25_follow_frequency;
    generation = rs.p25_follow_generation;
    rs.p25_follow_pending = false;
    taskEXIT_CRITICAL();

    if (!rs.p25_running || !rs.has_channel || rs.channel.mode != CODEPLUG_MODE_P25 ||
        !codeplug_frequency_is_valid(frequency) || rs.is_transmitting || generation != rs.channel_gen) {
        return;
    }
    if (frequency == rs.channel.rx_freq) {
        return;
    }
    rs.channel.rx_freq = frequency;
    lna(true, frequency);
    trx_tune(frequency);
    p25_radio_rx_retuned();
}

// The radio set up on a channel: the one asked for, or the beacon's frequency for a frame (radio_aprs.c)
void tune_channel(const codeplug_channel_t *next, bool valid)
{
    const factory_cal_t *cal = factory_cal_get();
    bool was_analog = is_analog();

    eco_reset(); // the channel is set up receiving: the power saving starts over

    // An analog channel only retuned: the receiver moved as it is, the squelch and the speaker left as they are (the
    // whole set up below closed the squelch at each step: a gap and a click in a satellite's downlink every few
    // seconds, #104)
    if (valid && rs.has_channel && was_analog && only_retuned(next)) {
        rs.channel.rx_freq = next->rx_freq;
        rs.channel.tx_freq = next->tx_freq;
        lna(true, rs.channel.rx_freq);
        trx_tune(rs.channel.rx_freq);
        return;
    }

    // P25: the modem back to DMR while the channel changes (p25_radio.c), started again below on a P25 channel
    if (rs.p25_running) {
        p25_radio_stop();
        rs.p25_running = false;
    }
    if (rs.nxdn_running) {
        nxdn_radio_stop();
        rs.nxdn_running = false;
    }
    if (rs.m17_running) {
        m17_radio_stop();
        rs.m17_running = false;
    }
    if (rs.ysf_running) {
        ysf_radio_stop();
        rs.ysf_running = false;
    }
    if (rs.dstar_running) {
        dstar_radio_stop();
        rs.dstar_running = false;
    }
    if (rs.dmrs_running) {
        dmr_soft_stop();
        rs.dmrs_running = false;
    }

    if (valid) {
        memcpy(&rs.channel, next, sizeof(rs.channel));
    }
    rs.has_channel = valid;
    rs.tx[RFSM_TX_KIND_VOICE] = tx_backend_of(&rs.channel, rs.has_channel);

    // The FM squelch of the channel left; in DMR the engine has the speaker and the LED, and the FD6818 audio register
    // its DMR setting (the FM value there stops the baseband to the HR_C7000: no DMR sync after a retune)
    if (was_analog) {
        squelch_close();
    }
    settled_at = xTaskGetTickCount() + pdMS_TO_TICKS(TUNE_SETTLE_MS);
    scan_settled_at = xTaskGetTickCount() + pdMS_TO_TICKS(SCAN_SETTLE_MS);
    scan_peak = 0;
    scan_samples = 0;
    // FM as the stock firmware: the speaker from the FD6818's audio output; through the baseband (switch low, as the
    // DMR receive needs it) the CPU, flash and display activity was heard in the FM audio
    taskENTER_CRITICAL();
    audio_sw_fm = is_analog();
    audio_switch();
    taskEXIT_CRITICAL();
    // The mic to the FD6818 for FM (high), to the modem's codec for DMR (low), set with the mode as the stock firmware
    // does: switched at each DMR transmission, it put a DC step and a click (to -32000) into the first 100 ms of the
    // capture, sent as a pop at the start of every transmission
    gpio_output(PIN_MIC_MUT, is_analog());
    samples_empty = true;
    signal_shown = 0;
    if (rs.dmr_running && (!rs.has_channel || is_analog())) {
        dmr_leave();
        rs.dmr_running = false;
    }
    if (!rs.has_channel) {
        lna(false, 0);
        trx_idle();
        vox_setup();
        post_signal();
        return;
    }

    if (is_analog()) {
        // FM set up (trxSetModeAndBandwidth()): the baseband, the FD6818 FM table and level, then the channel; AM and
        // SSB the same, then their demodulator
        modem_fm_receive(is_wide(), factory_cal_rx_dac_gain());
#if BOARD_VOLUME_POT
        trx_set_fm(rx_vol_set ? analog_level(rx_vol_target) : factory_cal_analog_rx_volume());
#else
        trx_set_fm(rx_vol_set ? rx_vol_target : factory_cal_analog_rx_volume());
#endif
        if (!is_fm()) {
            trx_set_demod(demod_of(rs.channel.mode));
        }
        modem_set_frequency_calibration(cal->valid, cal->osc_tune, cal->rx_adjust, factory_cal_mod_bias(rs.channel.tx_freq));
        receive_on();
    } else {
        // The FM audio path off (AUDIO_CONTROL bit 6): left on from an analog channel it kept the FD6818's
        // discriminator on the speaker, so every digital mode played the raw 4FSK as a loud noise while the modem
        // decoded the ID and the signal meter fine. Only soundSendData()'s playback path cleared it before, and only
        // once a call's audio started.
        modem_fm_audio(false);
        // DMR (trxSetModeAndBandwidth(), trxSetFrequency()): the FD6818 DMR table the first time, the engine stopped
        // while the frequency changes, then started on the channel
        if (rs.dmr_running) {
            dmr_retune();
        } else {
            trx_set_dmr();
        }
        modem_set_frequency_calibration(cal->valid, cal->osc_tune, cal->rx_adjust, factory_cal_mod_bias(rs.channel.tx_freq));
        receive_on();
        if (rs.dmr_running) {
            dmr_channel(&rs.channel);
        } else {
            dmr_enter(&rs.channel);
            rs.dmr_running = true;
        }
        // P25: the DMR engine set the modem up for 4FSK; the P25 receiver takes it over (physical layer receive)
        if (rs.channel.mode == CODEPLUG_MODE_P25) {
            p25_radio_start();
            rs.p25_running = true;
        }
        // NXDN: the DMR engine stands aside too; the modem records the discriminator (FM) for the NXDN receiver
        if (rs.channel.mode == CODEPLUG_MODE_NXDN) {
            nxdn_radio_start();
            rs.nxdn_running = true;
        }
        // M17: the discriminator recorded and demodulated in software, as NXDN (m17_radio.c)
        if (rs.channel.mode == CODEPLUG_MODE_M17) {
            m17_radio_start();
            rs.m17_running = true;
        }
        // YSF: the same, C4FM as P25's (ysf_radio.c)
        if (rs.channel.mode == CODEPLUG_MODE_YSF) {
            ysf_radio_start();
            rs.ysf_running = true;
        }
        // D-STAR: the same, GMSK (dstar_radio.c)
        if (rs.channel.mode == CODEPLUG_MODE_DSTAR) {
            dstar_radio_start();
            rs.dstar_running = true;
        }
        // DMR: received in software the same way (dmr_soft.c); the engine stands aside but transmits
        if ((rs.channel.mode == CODEPLUG_MODE_DMR) && dmr_soft_wanted()) {
            dmr_soft_start();
            rs.dmrs_running = true;
        }
    }
    vox_setup();
    post_signal();
}

// The shown signal: the average of the last readings, moved only by SIGNAL_MOVE or more (the stock firmware averages
// too; the raw reading jumps a step or two all the time)
static TickType_t signal_posted; // the last UI_DATA_SIGNAL of add_sample()

static void RAM_CODE add_sample(uint8_t signal)
{
    uint32_t sum = 0;

#if BOARD_VOLUME_POT
    last_sample_at = xTaskGetTickCount();
#endif

    // after a change of channel: the average from the first reading, not climbing from 0 (a dual watch's path, 135 ms,
    // never got to half its signal, and each step of the climb was a UI_DATA_SIGNAL: 70 a second)
    if (samples_empty) {
        if ((int32_t)(xTaskGetTickCount() - settled_at) < 0) {
            return; // the reading not settled yet (rx_settle())
        }
        samples_empty = false;
        memset(samples, signal, sizeof(samples));
    }
    samples[sample_index] = signal;
    sample_index = (uint8_t)((sample_index + 1) % SIGNAL_SAMPLES);
    for (int i = 0; i < SIGNAL_SAMPLES; i++) {
        sum += samples[i];
    }

    int32_t average = (int32_t)(sum / SIGNAL_SAMPLES);
    bool moved = abs(average - (int32_t)signal_shown) >= SIGNAL_MOVE;
    TickType_t now = xTaskGetTickCount();

<<<<<<< HEAD
    if ((moved >= SIGNAL_MOVE) || (moved <= -SIGNAL_MOVE)) {
#if BOARD_VOLUME_POT
        signal_shown = (uint8_t)average;
#else
        // Notify the UI only when the displayed, 3 dB-quantised reading changed: posting on every small reading moved
        // the meter and redrew the receive screen constantly (2026-11-28)
        int shown_before = radio_signal_dbm();

        signal_shown = (uint8_t)average;
        // The digital receivers do not post a signal when a call comes in: without this the screen stayed dark with
        // the volume at 0, though the signal was there
        if (!is_analog() && (radio_signal_dbm() != shown_before)) {
            TickType_t now = xTaskGetTickCount();

            if ((now - last_signal_post) >= pdMS_TO_TICKS(400)) {
                last_signal_post = now;
                post_signal();
            }
        }
#endif
=======
    if (moved) {
        signal_shown = (uint8_t)average;
    }
    // the signal moved, or something heard on a steady one (a weak signal): the screens drawn, a call's timer moves
    if (moved || (radio_is_receiving() && ((now - signal_posted) >= pdMS_TO_TICKS(SIGNAL_REDRAW_MS)))) {
        post_signal();
        signal_posted = now;
>>>>>>> e6b9fdc (Dual watch: every mode's caller, PC for a private call; a call's timer moves on a weak signal (#344))
    }

#if BOARD_VOLUME_POT
    // Every change of the displayed reading, throttled to one event in SIGNAL_POST_MS. Comparing this sample with the
    // previous one (and only while the reading was still moving) lost a change that landed inside the throttle's
    // window: after a transmission ended the meter held the level of the last call, fully lit, until something else
    // posted (2026-11-28). 200 ms, not 400: the average climbs over its ten samples (250 ms) and the meter has to show
    // the steps as they come, not jump to the level the call reached
    if (radio_signal_dbm() != posted_signal_dbm) {
        TickType_t now = xTaskGetTickCount();

        if ((now - last_signal_post) >= pdMS_TO_TICKS(SIGNAL_POST_MS)) {
            last_signal_post = now;
            post_signal();
        }
    }
#endif
}

#if BOARD_VOLUME_POT
// An idle digital channel: the meter reads the signal even when the engine is not running (read_signal(), radio.c).
// The engine's readings stop with it, between calls and after a transmission, and the meter then held the level of the
// last call - the screen looked like the transmission was still on (2026-11-28)
void radio_signal_sample(void)
{
    uint8_t signal;
    uint8_t noise;

    trx_read_signal(&signal, &noise);
    signal_raw = signal;
    noise_raw = noise;
    add_sample(signal);
}
#endif

/* The carrier beeps (applicationMain.c rxBeepsHandler()): the speaker on and off, the end beep a moment later; none
   while scanning (as the main firmware: beeps aren't allowed while scanning) */


void radio_set_scanning(bool on)
{
    if (on && !rs.dual_watch) { // a scan, not the dual watch (radio_set_dual_watch() comes first)
        radio_monitor(NULL);
    }
    rs.is_scanning = on;
}

bool radio_is_scanning(void)
{
    return rs.is_scanning;
}

void radio_set_dual_watch(bool on)
{
    rs.dual_watch = on;
}

static bool rx_beeps(void)
{
#if BOARD_VOLUME_POT
    // A carrier prompt at volume 0 would switch the amplifier on with the squelch: that is not silent (2026-11-28)
    if (radio_analog_muted()) {
        return false;
    }
#endif
    return !rs.is_scanning && (settings.beep_options & BEEP_RX_CARRIER) && (settings.audio_prompt_mode != SOUND_PROMPT_SILENT);
}

static void rx_beep_begin(void)
{
    if (rx_end_beep) {
        rx_end_beep = false; // the same over, interrupted a moment: no beeps
    } else if (rx_beeps()) {
        sound_play(SOUND_RX_BEGIN);
    }
}

static void rx_beep_end(void)
{
    if (rx_beeps()) {
        rx_end_beep = true;
        rx_end_beep_at = xTaskGetTickCount() + pdMS_TO_TICKS(RX_END_BEEP_MS);
    }
}

// The receive beeps off (a transmission starts)
void rx_beep_cancel(void)
{
    rx_end_beep = false;
}

void rx_beep_end_check(void)
{
    if (rx_end_beep && ((int32_t)(xTaskGetTickCount() - rx_end_beep_at) >= 0)) {
        rx_end_beep = false;
        sound_play(SOUND_RX_END);
    }
}

// A digital channel with a signal on it (dmr_signal()): any, whatever its colour code or timeslot (the FM broadcast
// radio makes way for it: the channel is not received while the radio plays, broadcast_check())
#define DIGITAL_BUSY_DBM (-105)
#define DIGITAL_FREE_DBM (-110)
static volatile bool digital_carrier = false;

bool radio_channel_busy(void)
{
    return rs.audio_needs_amp || (digital_carrier && !is_analog());
}

// The channel quiet: not busy for RADIO_QUIET_MS (radio_channel_quiet()); a UI_DATA_SIGNAL when that begins (the
// digital receivers switch their audio without one)
static bool quiet = true;
static TickType_t heard_at;

void quiet_check(void)
{
    bool busy = radio_channel_busy();
    bool now;

    if (busy) {
        heard_at = xTaskGetTickCount();
    }
    now = !busy && ((xTaskGetTickCount() - heard_at) >= pdMS_TO_TICKS(RADIO_QUIET_MS));
    if (now != quiet) {
        quiet = now;
        if (quiet) {
            post_signal();
        }
    }
}

bool radio_channel_quiet(void)
{
    return quiet && !radio_channel_busy(); // busy just now: before quiet_check() sees it
}

// The end of a transmission (a beacon) sets the FD6818's audio out again (trx_dmr_burst_rx()): muted again while
// the FM broadcast receiver has the audio switch (radio_broadcast_amp())
void broadcast_check(void)
{
    static bool transmitted = false;

    if (rs.is_transmitting) {
        transmitted = true;
    } else if (transmitted) {
        transmitted = false;
        if (audio_sw_broadcast) {
            trx_dmr_af(false);
        }
    }
}

// DMR: the signal and the noise for the S meter and the engine's SNR check (trxGetSNRMargindBm()); the engine does
// the rest (the green LED, the speaker). The receiver follows the timeslots: a reading in the other slot is the noise
// floor, even under a steady carrier (measured: 120 and 85 in turn), so the S meter takes the highest of the last
// DMR_PEAK_SAMPLES readings (100 ms at SAMPLE_MS: always one in the 30 ms slot of every 60 ms), not their average
#define DMR_PEAK_SAMPLES 4

void dmr_signal(void)
{
    static uint8_t recent[DMR_PEAK_SAMPLES];
    static uint8_t recent_index;
    uint8_t signal;
    uint8_t noise;
    uint8_t peak = 0;

    trx_read_signal(&signal, &noise);
    signal_raw = signal;
    noise_raw = noise;
    recent[recent_index] = signal;
    recent_index = (uint8_t)((recent_index + 1) % DMR_PEAK_SAMPLES);
    for (int i = 0; i < DMR_PEAK_SAMPLES; i++) {
        peak = (recent[i] > peak) ? recent[i] : peak;
    }
    add_sample(peak);

    int dbm = (int)peak - ((rs.channel.rx_freq >= UHF_FROM) ? 167 : 177);
    bool carrier = (dbm >= DIGITAL_BUSY_DBM) || (digital_carrier && (dbm >= DIGITAL_FREE_DBM));

    if (carrier != digital_carrier) {
        digital_carrier = carrier;
        post_signal();
    }
}

// The monitor on this channel (radio_monitor())
static bool RAM_CODE monitored(void)
{
    return rs.monitor && (rs.channel.rx_freq == rs.monitor_freq) && (rs.channel.mode == rs.monitor_mode);
}

void RAM_CODE squelch_check(void)
{
    uint8_t signal;
    uint8_t noise;
    bool fm = is_fm();
    bool monitor = monitored(); // held open: FM over any noise reading, AM / SSB from 0
    int level = monitor ? (fm ? SQUELCH_OPEN : 0) : (fm ? squelch_level() : rssi_squelch_level());
    // the receive tone of the channel, unless the analog filter of the quick menu is "none" (trxAnalogFilterLevel)
    bool tone = fm && !monitor && (rs.channel.rx_tone != CODEPLUG_CSS_NONE) && (settings.analog_filter_level != 0);
    bool open;
    bool close;

    trx_read_signal(&signal, &noise);
    signal_raw = signal;
    noise_raw = noise;
    add_sample(signal);

    if (fm) {
#if BOARD_VOLUME_POT
        // The noise reading at the edge of the squelch moves by several counts between two checks: a state holds for
        // two checks (50 ms) before it flips
        squelch_low = (noise < level) ? (uint8_t)(squelch_low < SQUELCH_FLAP ? squelch_low + 1 : squelch_low) : 0;
        squelch_high = (noise > (level + SQUELCH_HYSTERESIS))
                           ? (uint8_t)(squelch_high < SQUELCH_FLAP ? squelch_high + 1 : squelch_high)
                           : 0;
        open = (squelch_low >= SQUELCH_FLAP);
        close = (squelch_high >= SQUELCH_FLAP);
#else
        open = (noise < level);
        close = (noise > (level + SQUELCH_HYSTERESIS));
#endif
    } else {
        // 3 dB under the opening level, and for the hold time in a row: a moment under it (a dip of the modulation, a
        // pause between words) doesn't close it
        int hold = (codeplug_mode_is_ssb(rs.channel.mode) ? SQUELCH_HOLD_SSB_MS : SQUELCH_HOLD_AM_MS) / SAMPLE_MS;

        open = (signal >= level);
        if (signal >= (level - SQUELCH_HYSTERESIS)) {
            signal_low = 0;
        } else if (signal_low < hold) {
            signal_low++;
        }
        close = (signal_low >= hold);
    }
    if (!rs.has_carrier && open && ((int32_t)(xTaskGetTickCount() - settled_at) >= 0)) {
        rs.has_carrier = true;
        css_missing = 0;
#if BOARD_VOLUME_POT
        trx_af_out(!radio_analog_muted());
#else
        trx_af_out(true);
#endif
        leds_green(true);
        post_signal();
    } else if (rs.has_carrier && close) {
        if (rs.speaker_open) {
            rx_beep_end();
        }
        squelch_close();
        return;
    }
    if (!rs.has_carrier) {
        return;
    }

    bool tone_ok = !tone || trx_rx_tone_detected(rs.channel.rx_tone);

    if (!rs.speaker_open && tone_ok) {
        rs.speaker_open = true;
        css_missing = 0;
        // The FM audio path only for the analog modes: in a digital one the codec's playback drives the speaker, and
        // this path put the FD6818's raw discriminator on it (a loud noise under every signal, the ID and the signal
        // meter fine)
        if (is_analog()) {
            modem_fm_audio(true);
        }
#if BOARD_VOLUME_POT
        // Volume 0: the AF output (0x6040) still passes the discriminator's hiss, so the amplifier is kept off too -
        // the squelch, the receive indicator and the meter keep working. A carrier prompt would switch the amplifier
        // back on for its length, so there is none at volume 0 (rx_beeps())
        audio_amp(!radio_analog_muted());
#else
        audio_amp(true);
#endif
        rx_beep_begin();
        post_signal();
    } else if (rs.speaker_open && !tone_ok) {
        if (++css_missing >= CSS_HOLD) { // a tone is often lost a moment on a strong deviation
            rs.speaker_open = false;
            css_missing = 0;
            audio_amp(false);
            rx_beep_end();
            post_signal();
        }
    } else {
        css_missing = 0;
    }
}

// Scanning a digital channel: a DMR transmission without a repeater is on the air 27.5 ms of every 60, so a step of
// 50 ms sees it only with readings every few ms (SAMPLE_MS would give one or two, maybe in the gap)
#if BOARD_VOLUME_POT
static uint8_t pot_level;  // the last level taken from the potentiometer
static bool pot_level_seen;

uint8_t radio_analog_volume(void)
{
    return analog_level(rx_vol_target);
}

uint8_t radio_volume_percent(void)
{
    return rx_vol_target;
}

bool radio_volume_from_pot(uint8_t level)
{
    // The knob's position at power on sets the volume; on a change apply it at once. The first reading is used but not
    // reported, so the boot screen stays clear of a volume bubble.
    if (!pot_level_seen) {
        pot_level_seen = true;
        pot_level = level;
        rx_vol_target = level;
        apply_knob_volume(level);
        return false;
    }
    if (level == pot_level) {
        return false;
    }
    pot_level = level;
    rx_vol_target = level;
    apply_knob_volume(level);
    return true;
}
#endif

void radio_analog_volume_step(int steps)
{
    int level = (int)rx_vol_target + steps;

    if (level < 0) {
        level = 0;
#if BOARD_VOLUME_POT
    } else if (level > 100) {
        level = 100;
#else
    } else if (level > 15) {
        level = 15;
#endif
    }
    rx_vol_target = (uint8_t)level;
    apply_knob_volume(rx_vol_target);
}

bool scan_sampling(void)
{
    return rs.is_scanning && rs.dmr_running && !rs.is_transmitting && !eco_rx_off();
}

void scan_sample(void)
{
    uint8_t signal;
    uint8_t noise;

    if ((int32_t)(xTaskGetTickCount() - scan_settled_at) < 0) {
        return;
    }
    trx_read_signal(&signal, &noise);
    if (signal > scan_peak) {
        scan_peak = signal;
    }
    if (scan_samples < UINT16_MAX) {
        scan_samples++;
    }
}

// The DMR engine's audio amplifier (enableAudioAmp(), disableAudioAmp()): from its task or its interrupts
void RAM_CODE radio_dmr_audio(bool on)
{
    uint32_t psr = irq_save();

    rs.audio_needs_amp = on;
    audio_amp_update();
    irq_restore(psr);
}

void radio_beep_path(bool on)
{
    taskENTER_CRITICAL();
    beep_path = on;
    audio_switch();
    taskEXIT_CRITICAL();
    BOARD_BEEP_PATH_AF_OUT(on, rs.has_carrier);
}

void radio_beep_amp(bool on)
{
    taskENTER_CRITICAL();
    rs.beep_needs_amp = on;
    audio_amp_update();
    taskEXIT_CRITICAL();
}

// The FM broadcast receiver's amplifier, from its task (this waits). As the voice (voice_play.c): the path first, then
// the amplifier; off, the amplifier first, then the path back (switched under a running amplifier: a click). On a
// digital channel the path is the audio switch high, the FD6818's raw audio out muted before: the digital receivers
// take it through the switch low (to the baseband); high, it would be heard (no squelch). The channel is not received
// meanwhile (measured 2026-11-23: the switch high, no DMR call heard); radio_channel_busy() still sees a signal.
#define BROADCAST_PATH_SETTLE_MS 10
#define BROADCAST_AMP_STOP_MS    20

void radio_broadcast_amp(bool on)
{
    if (on && rs.has_channel && !is_analog() && !audio_sw_broadcast) {
        trx_dmr_af(false);
        taskENTER_CRITICAL();
        audio_sw_broadcast = true;
        audio_switch();
        taskEXIT_CRITICAL();
        vTaskDelay(pdMS_TO_TICKS(BROADCAST_PATH_SETTLE_MS));
    } else if (on && rs.has_channel && is_analog()) {
        // The receiver's audio and the FD6818's AF output share the speaker node (the switch's FD6818 side): without
        // this the discriminator's noise plays under the station - the DM-36 heard nothing else while the receiver
        // was not answering (2026-11-28)
        trx_af_out(false);
        vTaskDelay(pdMS_TO_TICKS(BROADCAST_PATH_SETTLE_MS));
    }
    taskENTER_CRITICAL();
    rs.broadcast_needs_amp = on;
    audio_amp_update();
    taskEXIT_CRITICAL();
    if (!on && audio_sw_broadcast) {
        vTaskDelay(pdMS_TO_TICKS(BROADCAST_AMP_STOP_MS));
        taskENTER_CRITICAL();
        audio_sw_broadcast = false;
        audio_switch();
        taskEXIT_CRITICAL();
        if (rs.has_channel && !is_analog()) {
            trx_dmr_af(true);
        }
    } else if (!on && rs.has_channel && is_analog()) {
#if BOARD_VOLUME_POT
        trx_af_out(!radio_analog_muted()); // the channel's audio back, as the squelch left it
#else
        trx_af_out(true);
#endif
    }
}

// FM: the noise under the squelch level (before the tone check)
bool radio_has_carrier(void)
{
    return rs.has_carrier;
}

// The speaker plays a received signal (FM squelch and tone open, or DMR audio)
bool radio_audio_heard(void)
{
    return rs.audio_needs_amp;
}

// Something heard: the FM squelch (and tone) open, or DMR / P25 audio playing (the screens' green line and S meter;
// speaker is the FM squelch's only)
bool radio_is_receiving(void)
{
    return rs.speaker_open || rs.audio_needs_amp;
}

uint8_t radio_signal(void)
{
    return signal_shown;
}

int radio_signal_dbm(void)
{
#if BOARD_VOLUME_POT
    // The meter shows the signal, not the receiver's audio state (2026-11-28): a carrier the squelch has not opened on
    // reads at its level too. What it must not do is hold a level with nothing on the air - the DM-32 reads -140 dBm
    // whenever the receiver is closed, and that is why its meter drops to zero the moment a call ends. No carrier (and
    // no reading for a while: the power saving's receiver off, the engine away) therefore reads zero here as well, or
    // the screen stayed fully lit after the transmission (2026-11-28). On a 3 dB grid, so a reading moving by a decibel
    // or two no longer flips a bar back and forth.
    // The DM-32's RSSI register and the DM-36's (0x67) do not read alike at all. S9+60 on the DM-32 is its full
    // scale: raw 255, and 255 - 195 = 60 dBm over an S9, so it saturates there and shows nothing stronger. On the
    // same signal the DM-36 read 74, with the standby noise at 54 (2026-11-28, read over the debug link during the
    // user's test). No constant offset lines those two up, so the meter is the straight line through the two
    // readings: the standby noise at S0's edge, raw 74 at S9+60. A band trim no longer applies.
    // The DM-32 saturates, so it cannot pin the middle of the scale down - this line is calibrated on the strong end
    // only. Below S9 it is still an extrapolation (2026-11-28).
    const int raw = (int)signal_shown;
    const int lowest = -121 - 6; // S0: under it there is no reading at all
    bool heard = rs.has_carrier || (digital_carrier && !is_analog());

    if (!heard || ((xTaskGetTickCount() - last_sample_at) > pdMS_TO_TICKS(SIGNAL_STALE_MS))) {
        return -140;
    }

    int dbm = SIGNAL_DBM_NOISE + ((raw - SIGNAL_RAW_NOISE) * 28) / 5;

    return (dbm < lowest) ? -140 : dbm;
#else
    // Nothing received, nothing shown: the standby noise read as S1 / S2, and its jitter flickered the meter. And on a
    // 3 dB grid, so a reading moving by a decibel or two no longer flips a bar back and forth (2026-11-28).
    // The digital receivers run without a squelch: their carrier is digital_carrier, not rs.has_carrier. Gating on the
    // latter alone left DMR / P25 / NXDN / M17 with no S-meter movement at all (2026-11-28)
    if (!rs.has_carrier && !(digital_carrier && !is_analog())) {
        return -140;
    }

    // DM-36's RSSI reads some 18 dB (3 S points) higher than the DM-32's at the same place and frequency (2026-11-28)
    int dbm = (int)signal_shown - ((rs.channel.rx_freq >= UHF_FROM) ? 185 : 195);

    return (dbm / 3) * 3;
#endif
}

uint8_t radio_signal_raw(void)
{
    return signal_raw;
}

uint8_t radio_scan_peak(uint16_t *samples)
{
    taskENTER_CRITICAL();
    uint8_t peak = scan_peak;
    uint16_t n = scan_samples;
    taskEXIT_CRITICAL();

    if (samples != NULL) {
        *samples = n;
    }
    return peak;
}

uint8_t radio_noise(void)
{
    return noise_raw;
}
