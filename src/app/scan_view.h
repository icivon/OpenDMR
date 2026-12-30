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

#ifndef DM32_SCAN_VIEW_H
#define DM32_SCAN_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "widgets.h"

/* The scan page: what the channel and VFO screens draw while they scan (or stand stopped on a signal), instead of
   their own page. The scan itself stays theirs (scan.c, their scan_step()); they hand the view each step's reading
   and the scan's state, the view keeps them: a bar a frequency (VFO: the range in SCAN_VIEW_BINS bins) or a channel
   (a zone's channels in turn), a mark where a signal stopped it, the last ones it stopped on. */

#define SCAN_VIEW_BINS 110 // 2 px each over the safe width
#define SCAN_VIEW_HITS 4 // the last first
#define SCAN_VIEW_RECENT_ROWS 3 // of them on the page (no stop)
#define SCAN_VIEW_CHIPS 2       // FM's information: chips

typedef struct {
    uint32_t value; // the frequency (10 Hz) or the channel's number
    int16_t dbm;    // the strongest reading while it stood there
    uint8_t count;  // times it stopped there
} scan_hit_t;

typedef struct {
    bool channels;    // bins: positions 0 .. high in a zone (low 0), else frequencies low .. high
    uint32_t low;
    uint32_t high;
    uint8_t bins[SCAN_VIEW_BINS];  // dBm + 200 of the last reading there; 0: none yet
    uint8_t marks[SCAN_VIEW_BINS]; // a signal stopped the scan there
    scan_hit_t hits[SCAN_VIEW_HITS]; // the last first
    uint8_t hit_count;
    bool on_signal; // as the last scan_view_track()
    int16_t last_bin; // of the last reading
    uint32_t passes;  // the sweep's, as last seen (scan_view_sweep())
    uint8_t over[(SCAN_VIEW_BINS + 7) / 8]; // the bins with a signal in the last pass (a recent one comes up once)
    uint32_t near;    // recent signals this close are one (the strongest's value kept); 0: the same value only
} scan_view_t;

// A new scan over low .. high (frequencies) or positions 0 .. high (channels): the bars and marks cleared when the
// range is another one than last time, the hits kept
void scan_view_start(scan_view_t *v, bool channels, uint32_t low, uint32_t high);
// The reading of a step before it moves on: at, the frequency or the position; frequency for the dBm scale
void scan_view_reading(scan_view_t *v, uint32_t at, uint8_t signal, uint32_t frequency);
// The radio's sweep (radio_sweep_read()): its bins (raw, SCAN_VIEW_BINS of them) and passes; a pass done goes into
// the waterfall. frequency: for the dBm scale; a bin at or over threshold (dBm, 0: none) gets its mark
void scan_view_sweep(scan_view_t *v, const uint8_t *signals, uint32_t passes, uint32_t frequency, int threshold);
// The bin of at (frequency or position); -1: outside the range
int scan_view_bin(const scan_view_t *v, uint32_t at);
// The noise floor of the bars, dBm; 0: nothing read yet
int scan_view_floor(const scan_view_t *v);
// A signal seen at value (frequency or channel number): the newest recent one (once more when it was there)
void scan_view_hit(scan_view_t *v, uint32_t value, int dbm);
// Each tick: on a signal now (scan_on_signal()); a new stop is a hit of value (frequency or channel number) at at
void scan_view_track(scan_view_t *v, bool on_signal, uint32_t at, uint32_t value, int dbm);

typedef struct {
    const char *left;  // the header line: "VFO A", the zone
    const char *right; // the range, the skipped count; NULL: none
    uint32_t cursor;   // the cursor (frequency or position): a line, its label over it
    const char *cursor_label; // NULL: none
    uint32_t stop;     // where it stands on a signal (frequency or position): a line in the receive colour, it large
                       // below with what is decoded; 0: none (the recent signals below)
    uint32_t frequency; // the stop's
    const char *name; // a channel's name above its frequency; NULL (VFO): the frequency large
    const char *info_title; // decoded at the stop: the caller (callsign), in the receive colour; NULL: chips instead
    const char *info_text;  // after it: its ID, name
    const char *info_line;  // the second line: the talk group, the slot, the code
    const char *chips[SCAN_VIEW_CHIPS]; // no caller: FM's bandwidth, tone ... (NULL: none)
    int threshold;    // dBm, a line across the bars; 0: none (scan_threshold())
    int dbm;          // the signal there now (radio_signal_dbm())
    void (*hit_name)(uint32_t value, char *out, size_t size); // a channel's; NULL: the frequency
    // The scan identifies the signals (scan_ident.h): the recent ones are its, what each is; NULL: the hits
    bool (*identified)(int row, uint32_t *frequency, char *what, size_t size, int *dbm);
} scan_view_page_t;

// The page between the header line and the bottom bar (the screen draws the status bar and the bottom bar: its keys)
void scan_view_draw(const scan_view_t *v, const scan_view_page_t *page);

#endif
