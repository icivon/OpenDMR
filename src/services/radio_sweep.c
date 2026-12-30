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
 * OpenDMR, the sweep (radio.h radio_sweep_start(), #576): the receiver steps over a row of frequencies, a short wait
 * on each, and keeps the signal reading of each in bins (a bin the strongest of its points in this pass). It runs in
 * the radio task (radio.c: one point a wake, the state machine waiting meanwhile, so no squelch, no audio, no
 * transmission) on an analog channel the screen set (an FM copy); only the frequency and the LNA change on each point
 * (trx_tune(), as only_retuned()). The scan's sweep also looks for a signal: a point SIGNAL_RISE over the floor (a
 * moving average of the points under it) and not under the threshold stops it there (radio_sweep_found()).
 */

#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "trx.h"
#include "radio_internal.h"

#define SIGNAL_RISE  8 // raw steps (about dB), as the scan's DMR check (scan.c)
#define FLOOR_WEIGHT 8
#define PEAK_DB       3    // the points this close to the strongest are its top (radio_sweep_t.peak)
#define PEAK_SPAN     1250 // 10 Hz: a top no wider than a channel: the next channel's signal is another one
#define PEAK_LOOK     10000 // 10 Hz: this far past a signal, for a stronger one whose side it is
#define PEAK_FLOOR_Q4 8    // a trigger lifts the floor a little: a noisier part of the range stops it only a few times
// The middle measured again before the sweep reports a signal: its points held through a frame of DMR without a repeater
// (on the air 27.5 ms of 60: read once, its middle came out 2.5 kHz off, and it was not identified there)
#define CENTRE_SPAN    750 // 10 Hz: to each side
#define CENTRE_STEP    250 // 10 Hz at least from one to the next
#define CENTRE_POINTS  7
#define CENTRE_HOLD_MS 60
#define CENTRE_READ_MS 5
#define JUMP_POINTS       16 // points: a farther tune is a jump
#define JUMP_SETTLE_TIMES 4  // a jump's wait in settle_ms: the first bin of a pass read as the others

static struct {
    volatile bool on; // asked for (radio_sweep_start(), radio_sweep_stop())
    volatile uint32_t gen;
    radio_sweep_t s;
    uint32_t from;
} ask;

static bool running;     // the receiver is being stepped (radio task)
static uint32_t gen;     // the request running
static uint32_t at;      // the point tuned now
static TickType_t tuned; // when
static TickType_t settle; // its wait (tune())
static uint32_t near; // radio_sweep_t.near until the sweep is past it
static int16_t last_bin;
static uint16_t floor_q4; // the floor, 16ths of a raw step; 0: none yet
static uint8_t bins[RADIO_SWEEP_MAX];
static uint16_t peaks[RADIO_SWEEP_MAX]; // the point of each bin's reading (its strongest), from the bin's first
static struct {
    uint8_t signal; // the strongest reading; 0: no signal under way
    uint8_t start;  // the first point's
    uint32_t first;
    uint32_t last;
} top; // radio_sweep_t.peak: the signal the sweep is going over
static struct {
    uint32_t point[CENTRE_POINTS];
    uint8_t signal[CENTRE_POINTS];
    uint8_t count; // 0: not measuring one
    uint8_t now;
} centre;
static volatile uint32_t passes;
static volatile bool found;
static volatile uint32_t found_frequency;
static volatile int16_t found_dbm;
static volatile uint32_t position; // the frequency tuned now (radio_sweep_position())

static bool same_row(const radio_sweep_t *a, const radio_sweep_t *b)
{
    return (a->first == b->first) && (a->step == b->step) && (a->count == b->count) && (a->bins == b->bins);
}

bool radio_sweep_start(const radio_sweep_t *sweep, uint32_t from)
{
    if ((sweep->count < 2) || (sweep->bins < 2) || (sweep->bins > RADIO_SWEEP_MAX) || (sweep->step == 0) ||
        (sweep->settle_ms == 0)) {
        return false;
    }
    taskENTER_CRITICAL();
    if (!same_row(sweep, &ask.s)) { // another row: its readings from nothing
        memset(bins, 0, sizeof(bins));
        memset(peaks, 0, sizeof(peaks));
        passes = 0;
        floor_q4 = 0;
    }
    ask.s = *sweep;
    ask.from = (from < sweep->count) ? from : 0;
    ask.gen++;
    ask.on = true;
    found = false;
    taskEXIT_CRITICAL();
    radio_wake();
    return true;
}

void radio_sweep_stop(void)
{
    ask.on = false;
    found = false;
    radio_wake();
}

uint32_t radio_sweep_read(uint8_t *out, uint16_t count)
{
    uint32_t n;

    if (count > RADIO_SWEEP_MAX) {
        count = RADIO_SWEEP_MAX;
    }
    taskENTER_CRITICAL();
    memcpy(out, bins, count);
    n = passes;
    taskEXIT_CRITICAL();
    return n;
}

bool radio_sweep_found(uint32_t *frequency, int *dbm)
{
    bool was;

    taskENTER_CRITICAL();
    was = found;
    found = false;
    if (was) {
        *frequency = found_frequency;
        *dbm = found_dbm;
    }
    taskEXIT_CRITICAL();
    return was;
}

uint32_t radio_sweep_position(void)
{
    return position;
}

static uint32_t point(uint32_t i)
{
    if (ask.s.step == RADIO_STEP_8K33) {
        return radio_8k33_frequency(radio_8k33_number(ask.s.first) + i);
    }
    return ask.s.first + (i * ask.s.step);
}

// The first point of a bin (work(): bin = point * bins / count)
static uint32_t bin_first(uint32_t bin)
{
    return (uint32_t)((((uint64_t)bin * ask.s.count) + ask.s.bins - 1U) / ask.s.bins);
}

uint32_t radio_sweep_peak(uint16_t bin)
{
    uint32_t frequency = 0;

    taskENTER_CRITICAL();
    if ((bin < ask.s.bins) && (bins[bin] != 0)) {
        frequency = point(bin_first(bin) + peaks[bin]);
    }
    taskEXIT_CRITICAL();
    return frequency;
}

static void tune(uint32_t i)
{
    uint32_t frequency = point(i);
    uint32_t jump = (i > at) ? (i - at) : (at - i);

    // A jump (back to the start of the row, a new start): the synthesiser a longer way, more time to lock
    settle = pdMS_TO_TICKS(ask.s.settle_ms * ((jump > JUMP_POINTS) ? JUMP_SETTLE_TIMES : 1U));
    at = i;
    position = frequency;
    lna(true, frequency);
    trx_tune(frequency);
    tuned = xTaskGetTickCount();
}

// The receiver back on the channel's frequency, as only_retuned() leaves it
static void end(void)
{
    running = false;
    if (rs.has_channel) {
        lna(true, rs.channel.rx_freq);
        trx_tune(rs.channel.rx_freq);
    }
}

static int dbm_of(uint8_t signal, uint32_t frequency) // radio.h radio_signal()
{
    return (int)signal - radio_rssi_offset(frequency); // the board's raw-to-dBm offset (DM-32: 167 / 177)
}

// A signal at point i: over the floor, and not under the threshold (dBm)
static bool candidate(uint8_t signal, uint32_t frequency)
{
    int threshold = ask.s.threshold_dbm;

    if (floor_q4 == 0) {
        floor_q4 = (uint16_t)(signal * 16);
        return false;
    }
if (near != 0) {
        uint32_t apart = (frequency > near) ? (frequency - near) : (near - frequency);

        if (apart > PEAK_LOOK) {
            near = 0; // past it: in the next pass it may be gone
        }
        if (radio_sweep_is_side(apart, ask.s.near_dbm - dbm_of(signal, frequency))) {
            return false;
        }
    }
    if ((threshold != 0) && (dbm_of(signal, frequency) < threshold)) {
        return false;
    }
    return (signal * 16) >= (floor_q4 + (SIGNAL_RISE * 16));
}

// The reading of point at into the signal the sweep is going over (over: a candidate()); true: the sweep looked far
// enough past it (or the row ends), its middle point in *middle
static bool top_passed(uint8_t signal, bool over, bool row_ends, uint32_t *middle)
{
    uint32_t gap = ((at > top.last) ? (at - top.last) : (top.last - at)) * ask.s.step;
    uint32_t width = ((at > top.first) ? (at - top.first) : (top.first - at)) * ask.s.step;
    int rise = (int)signal - top.signal;
    bool climbs;

    if (top.signal == 0) {
        climbs = over; // its first point
    } else if (gap < PEAK_SPAN) {
        climbs = over && (rise > 0) && ((signal >= (top.start + PEAK_DB)) || (width >= PEAK_SPAN));
    } else {
        climbs = over && radio_sweep_is_side(gap, rise); // what it had was the side of this one
    }
    if (climbs) {
        top.signal = signal;
        top.start = signal;
        top.first = at;
        top.last = at;
        gap = 0;
    } else if (over && (top.signal != 0) && (rise > -PEAK_DB) && (width < PEAK_SPAN)) {
        top.signal = (rise > 0) ? signal : top.signal;
        top.last = at;
        gap = 0;
    }
    if ((top.signal == 0) || ((gap < PEAK_LOOK) && !row_ends)) {
        return false;
    }
    *middle = (top.first + top.last) / 2U;
    return true;
}

// The points to measure around middle, inside the row
static void centre_start(uint32_t middle)
{
    uint32_t apart = (CENTRE_STEP + ask.s.step - 1U) / ask.s.step;
    int side = (int)((CENTRE_SPAN + (apart * ask.s.step) - 1U) / (apart * ask.s.step));

    memset(&centre, 0, sizeof(centre));
    for (int i = -side; (i <= side) && (centre.count < CENTRE_POINTS); i++) {
        int64_t p = (int64_t)middle + (i * (int64_t)apart);

        if ((p >= 0) && (p < (int64_t)ask.s.count)) {
            centre.point[centre.count++] = (uint32_t)p;
        }
    }
    tune(centre.point[0]);
}

// A reading of the point held; true: all measured, the middle of the strongest ones in *middle
static bool centre_read(uint8_t signal, uint32_t *middle)
{
    uint8_t best = 0;
    int first = -1;
    int last = 0;

    if (signal > centre.signal[centre.now]) {
        centre.signal[centre.now] = signal;
    }
    if ((xTaskGetTickCount() - tuned) < pdMS_TO_TICKS(CENTRE_HOLD_MS)) {
        settle += pdMS_TO_TICKS(CENTRE_READ_MS);
        return false;
    }
    if (++centre.now < centre.count) {
        tune(centre.point[centre.now]);
        return false;
    }
    for (int i = 0; i < centre.count; i++) {
        best = (centre.signal[i] > best) ? centre.signal[i] : best;
    }
    for (int i = 0; i < centre.count; i++) {
        if ((centre.signal[i] + PEAK_DB) > best) {
            first = (first < 0) ? i : first;
            last = i;
        }
    }
    top.signal = best;
    *middle = (centre.point[first] + centre.point[last]) / 2U;
    centre.count = 0;
    return true;
}

static uint32_t next(uint32_t i)
{
    if (ask.s.direction < 0) {
        return (i == 0) ? (ask.s.count - 1) : (i - 1);
    }
    return ((i + 1) >= ask.s.count) ? 0 : (i + 1);
}

// A signal for radio_sweep_found(): the receiver stays there, the screen sets the channel to check it
static void report(uint32_t frequency, uint8_t signal)
{
    found_frequency = frequency;
    found_dbm = (int16_t)dbm_of(signal, frequency);
    found = true;
    ask.on = false;
    running = false;
}

// Each wake of the radio task, after a new channel was handed to the machine (applied: it moved the receiver, the
// point is tuned again); true: sweeping, the machine's pass left out. It runs only on an analog channel that is set up
// and receiving: a channel still to apply, the PTT or a transmission end it (the machine then does its work), and it
// goes on after them.
bool radio_sweep_work(bool applied)
{
    bool can = ask.on && rs.has_channel && is_analog() && !rs.ssbs_running && !rs.has_new_channel &&
               !rs.ptt_down && !rs.is_transmitting;

    if (!can) {
        if (running) {
            end();
        }
        return false;
    }
    if (!running || applied || (gen != ask.gen)) {
        // on in the bin it stopped in: its strongest point kept
        if (last_bin != (int)(((uint64_t)ask.from * ask.s.bins) / ask.s.count)) {
            last_bin = -1;
        }
        bool same = running && (gen == ask.gen);

        running = true;
        gen = ask.gen;
        top.signal = 0;
        centre.count = 0;
        near = ask.s.near;
        squelch_close(); // no audio while the receiver steps
        tune(same ? at : ask.from);
        return true;
    }
    if ((xTaskGetTickCount() - tuned) < settle) {
        return true; // woken early (radio_wake())
    }

    uint8_t signal;
    uint8_t noise;
    uint32_t frequency = point(at);
    int bin = (int)(((uint64_t)at * ask.s.bins) / ask.s.count);
    uint32_t after = next(at);

    trx_read_signal(&signal, &noise);
    if (centre.count != 0) {
        uint32_t middle;

        if (centre_read(signal, &middle)) {
            report(point(middle), top.signal);
            return false;
        }
        return true;
    }
    taskENTER_CRITICAL();
    if ((bin != last_bin) || (signal > bins[bin])) { // a bin of many points: the strongest of this pass
        bins[bin] = signal;
        uint32_t offset = at - bin_first((uint32_t)bin);

        peaks[bin] = (uint16_t)((offset > UINT16_MAX) ? UINT16_MAX : offset);
    }
    if (((ask.s.direction < 0) ? after > at : after < at)) {
        passes++;
    }
    taskEXIT_CRITICAL();
    last_bin = (int16_t)bin;

    bool over = ask.s.trigger && candidate(signal, frequency);
    bool stop = over;

    if (ask.s.trigger && ask.s.peak) {
        uint32_t middle = at;

        stop = top_passed(signal, over, (ask.s.direction < 0) ? (after > at) : (after < at), &middle);
        if (stop) {
            floor_q4 = (uint16_t)(floor_q4 + PEAK_FLOOR_Q4);
            centre_start(middle);
            return true;
        }
    }
    if (stop) {
        report(frequency, signal);
        return false;
    }
    if (ask.s.trigger && !over) {
        floor_q4 = (uint16_t)((((uint32_t)floor_q4 * (FLOOR_WEIGHT - 1)) + (signal * 16U) + (FLOOR_WEIGHT / 2)) /
                              FLOOR_WEIGHT);
    }
    tune(after);
    return true;
}

// How long the radio task may sleep: until the point tuned has settled
uint32_t radio_sweep_wait_ms(uint32_t otherwise)
{
    if (!running) {
        return otherwise;
    }
    TickType_t gone = xTaskGetTickCount() - tuned;
    TickType_t settle = pdMS_TO_TICKS(ask.s.settle_ms);

    return (gone >= settle) ? 1 : (uint32_t)(settle - gone);
}
