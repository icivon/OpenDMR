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
 * OpenDMR, the scan page (scan_view.h), from the header line down: the bars of the range (a bin each, the last
 * reading there, shaded; green over the threshold, its dashed line; the cursor where the scan is, a mark under the
 * bins a signal stopped it in), the waterfall (the pass going on at the top, the passes before it under it, older
 * lower: a colour a strength), the frequency large (or the channel's name and frequency), then the signal there and
 * the last stop.
 */

#include <stdio.h>
#include <string.h>
#include "draw.h"
#include "paint.h"
#include "framebuffer.h"
#include "fonts.h"
#include "text.h"
#include "radio.h"
#include "scan_view.h"

#define BAR        2
#define BARS_TOP   66
#define BARS_BOT   138
#define MARK_Y     140 // a mark: 2 rows high, under its bin
#define WF_TOP     144
#define WF_ROWS    64
#define WF_ROW_PX  3 // rows a pass: the waterfall moves on a long pass too
#define WF_PASSES  (WF_ROWS / WF_ROW_PX) // the one going on and the finished ones kept
#define BIG_Y      213 // the frequency's line top (Saira 30: its digits' ink rows 14 - 35)
#define NAME_Y     212
#define LINE_Y     256 // the signal here, the last stop (a channel: under its name)
#define INFO_Y     250 // under the large frequency: what is decoded there, two lines
#define INFO_PITCH 17
#define RECENT_Y   211 // no stop: the recent signals' label, then their rows
#define RECENT_ROW 229
#define RECENT_PITCH 19
#define HIT_RISE_DB 15 // the threshold off: a bin this much over the noise is a signal (a recent one)
#define DBM_HIGH   (-50)
#define DBM_LOW    (-125)
#define GRID_ALPHA 70 // the grid: the line colour, faint (light on every theme)
#define LEVELS     16 // the waterfall's colours
#define WF_SPAN    30 // dB over the noise the waterfall's colours span: the noise its own texture, a signal bright
#define WF_UNDER   4  // dB under the floor its darkest colour: the noise's dips not cut off

// The waterfall: a 4 bit level a bin, two bins a byte; rows in a ring, wf_head the newest finished pass. One for both
// screens: one scan at a time
static uint8_t wf[WF_PASSES - 1][SCAN_VIEW_BINS / 2];
static uint8_t wf_head;
static uint8_t wf_count;
static uint16_t lut[LEVELS];
static bool lut_ready;

static int bin_of(const scan_view_t *v, uint32_t at)
{
    uint32_t span = v->high - v->low + 1;
    uint32_t offset;

    if ((at < v->low) || (at > v->high) || (span == 0)) {
        return -1;
    }
    offset = at - v->low;
    return (int)(((uint64_t)offset * SCAN_VIEW_BINS) / span);
}

/* A row's noise floor (stored dBm + 200): the mean of the bins under the row's mean, so a few strong signals or deaf
   points don't move it; 0: nothing read yet */
static int floor_of(const uint8_t *bins)
{
    int sum = 0;
    int n = 0;
    int mean;

    for (int i = 0; i < SCAN_VIEW_BINS; i++) {
        if (bins[i] != 0) {
            sum += bins[i];
            n++;
        }
    }
    if (n == 0) {
        return 0;
    }
    mean = sum / n;
    sum = 0;
    n = 0;
    for (int i = 0; i < SCAN_VIEW_BINS; i++) {
        if ((bins[i] != 0) && (bins[i] <= mean)) {
            sum += bins[i];
            n++;
        }
    }
    return sum / n;
}

// A bin's waterfall colour: from its row's noise floor (floor_of()) up WF_SPAN dB
static uint8_t level_of(uint8_t stored, int floor)
{
    int level;

    if (stored == 0) {
        return 0;
    }
    level = (((int)stored - (floor - WF_UNDER)) * (LEVELS - 1)) / (WF_SPAN + WF_UNDER);
    return (uint8_t)((level < 0) ? 0 : ((level >= LEVELS) ? (LEVELS - 1) : level));
}

// A finished pass into the waterfall
static void wf_push(const scan_view_t *v)
{
    int floor = floor_of(v->bins);

    wf_head = (uint8_t)((wf_head + 1) % (WF_PASSES - 1));
    for (int i = 0; i < SCAN_VIEW_BINS; i += 2) {
        wf[wf_head][i / 2] = (uint8_t)((level_of(v->bins[i], floor) << 4) | level_of(v->bins[i + 1], floor));
    }
    if (wf_count < (WF_PASSES - 1)) {
        wf_count++;
    }
}

int scan_view_bin(const scan_view_t *v, uint32_t at)
{
    return bin_of(v, at);
}

int scan_view_floor(const scan_view_t *v)
{
    int floor = floor_of(v->bins);

    return (floor != 0) ? (floor - 200) : 0;
}

void scan_view_start(scan_view_t *v, bool channels, uint32_t low, uint32_t high)
{
    if ((v->channels != channels) || (v->low != low) || (v->high != high)) {
        memset(v->bins, 0, sizeof(v->bins));
        memset(v->marks, 0, sizeof(v->marks));
        memset(v->over, 0, sizeof(v->over));
        wf_count = 0;
    }
    v->channels = channels;
    v->low = low;
    v->high = high;
    v->on_signal = false;
    v->last_bin = -1;
    v->passes = 0;
}

void scan_view_reading(scan_view_t *v, uint32_t at, uint8_t signal, uint32_t frequency)
{
    int bin = bin_of(v, at);
    int dbm = (int)signal - radio_rssi_offset(frequency); // radio.h radio_signal()

    if ((bin < 0) || (signal == 0)) {
        return;
    }
    dbm = (dbm < -199) ? -199 : ((dbm > 55) ? 55 : dbm);
    // A bin of many steps (a wide range): the strongest of this pass through it
    if ((bin != v->last_bin) || (v->bins[bin] < (uint8_t)(dbm + 200))) {
        v->bins[bin] = (uint8_t)(dbm + 200);
    }
    v->last_bin = (int16_t)bin;
}

void scan_view_hit(scan_view_t *v, uint32_t value, int dbm)
{
    scan_hit_t hit = {value, (int16_t)dbm, 1};
    int n = v->hit_count;

    for (int i = 0; i < v->hit_count; i++) {
        uint32_t apart = (v->hits[i].value > value) ? (v->hits[i].value - value) : (value - v->hits[i].value);

        if (apart <= v->near) {
            hit.count = (uint8_t)((v->hits[i].count < 255) ? (v->hits[i].count + 1) : 255);
            hit.value = (v->hits[i].dbm > dbm) ? v->hits[i].value : value;
            hit.dbm = (int16_t)((v->hits[i].dbm > dbm) ? v->hits[i].dbm : dbm);
            n = i;
            break;
        }
    }
    if (n >= SCAN_VIEW_HITS) {
        n = SCAN_VIEW_HITS - 1; // the oldest goes
    } else if (n == v->hit_count) {
        v->hit_count++;
    }
    memmove(&v->hits[1], &v->hits[0], (size_t)n * sizeof(v->hits[0]));
    v->hits[0] = hit;
}

static bool over_get(const scan_view_t *v, int bin)
{
    return (bin >= 0) && (bin < SCAN_VIEW_BINS) && ((v->over[bin / 8] >> (bin % 8)) & 1U);
}

/* A finished pass of the sweep: its signals (a bin at or over the level, the strongest of its neighbours) are recent
   signals, once each time they come up (not over in the pass before, there or beside it: a carrier staying on is one
   hit). Where: the bin's strongest point (radio_sweep_peak()) */
static void sweep_hits(scan_view_t *v, int threshold)
{
    uint8_t over[sizeof(v->over)] = {0};
    int floor = floor_of(v->bins);
    int level = (threshold != 0) ? (threshold + 200) : ((floor != 0) ? (floor + HIT_RISE_DB) : 255);

    for (int i = 0; i < SCAN_VIEW_BINS; i++) {
        int s = v->bins[i];

        if ((s == 0) || (s < level)) {
            continue;
        }
        over[i / 8] |= (uint8_t)(1U << (i % 8));
        if (((i > 0) && (v->bins[i - 1] > s)) || ((i < (SCAN_VIEW_BINS - 1)) && (v->bins[i + 1] >= s))) {
            continue; // a neighbour is its peak
        }
        if (!over_get(v, i - 1) && !over_get(v, i) && !over_get(v, i + 1)) {
            uint32_t f = radio_sweep_peak((uint16_t)i);

            if (f != 0) {
                scan_view_hit(v, f, s - 200);
            }
        }
    }
    memcpy(v->over, over, sizeof(over));
}

void scan_view_sweep(scan_view_t *v, const uint8_t *signals, uint32_t passes, uint32_t frequency, int threshold)
{
    int offset = radio_rssi_offset(frequency); // radio.h radio_signal()

    if (passes != v->passes) { // a pass done: it goes into the waterfall as it was, its signals into the recent ones
        if (v->passes != 0) {
            wf_push(v);
            sweep_hits(v, threshold);
        }
        v->passes = passes;
    }
    for (int i = 0; i < SCAN_VIEW_BINS; i++) {
        int dbm = (int)signals[i] - offset;

        dbm = (dbm < -199) ? -199 : ((dbm > 55) ? 55 : dbm);
        v->bins[i] = (signals[i] != 0) ? (uint8_t)(dbm + 200) : 0;
        if ((threshold != 0) && (signals[i] != 0) && (dbm >= threshold)) {
            v->marks[i] = 1; // over the threshold once: marked
        }
    }
}

void scan_view_track(scan_view_t *v, bool on_signal, uint32_t at, uint32_t value, int dbm)
{
    bool rising = on_signal && !v->on_signal;

    v->on_signal = on_signal;
    if (!on_signal) {
        return;
    }
    int bin = bin_of(v, at);

    if (bin >= 0) {
        v->marks[bin] = 1;
    }
    if (rising) {
        scan_view_hit(v, value, dbm);
    } else if ((v->hit_count > 0) && (dbm > v->hits[0].dbm)) {
        v->hits[0].dbm = (int16_t)dbm;
    }
}

// Blue (the noise) through light blue, cyan and yellow to red (strong): light enough to read on the dark theme
static void lut_make(void)
{
    static const uint32_t STOPS[] = {0x2858B4, 0x3C8CF0, 0x3CDCF0, 0xFFE646, 0xFF5032};
    const int segments = (int)(sizeof(STOPS) / sizeof(STOPS[0])) - 1;

    for (int i = 0; i < LEVELS; i++) {
        int pos = (i * segments * 256) / (LEVELS - 1);
        int k = pos / 256;

        if (k >= segments) {
            lut[i] = paint_rgb(STOPS[segments]);
        } else {
            lut[i] = paint_mix(paint_rgb(STOPS[k]), paint_rgb(STOPS[k + 1]), pos % 256);
        }
    }
    lut_ready = true;
}

static int32_t y_of(int dbm)
{
    dbm = (dbm < DBM_LOW) ? DBM_LOW : ((dbm > DBM_HIGH) ? DBM_HIGH : dbm);
    return BARS_BOT - (((dbm - DBM_LOW) * (BARS_BOT - BARS_TOP)) / (DBM_HIGH - DBM_LOW));
}

static void draw_bars(const scan_view_t *v, const scan_view_page_t *page, int cursor, int stop)
{
    uint16_t background = theme_colour(THEME_COLOUR_BACKGROUND);
    char label[8];

    if (!fb_window_rows(BARS_TOP - 8, MARK_Y + 2)) {
        return;
    }
    for (int dbm = -120; dbm < DBM_HIGH; dbm += 20) {
        paint_fill(WIDGET_SAFE, y_of(dbm), SCAN_VIEW_BINS * BAR, 1, theme_colour(THEME_COLOUR_LINE), GRID_ALPHA);
    }
    for (int i = 0; i < SCAN_VIEW_BINS; i++) {
        int32_t x = WIDGET_SAFE + (i * BAR);

        if (v->bins[i] != 0) {
            int dbm = (int)v->bins[i] - 200;
            int32_t top = y_of(dbm);
            bool over = (page->threshold != 0) && (dbm >= page->threshold);
            uint16_t colour = theme_colour(over ? THEME_COLOUR_RX : THEME_COLOUR_ACCENT);

            if (top < BARS_BOT) { // shaded: the colour at the top, lighter down to the base line
                paint_vgradient(x, top, BAR, BARS_BOT - top, colour, paint_mix(colour, background, 170));
            }
        }
        if (v->marks[i]) {
            draw_fill_rect(x, MARK_Y, BAR, 2, THEME_COLOUR_RX);
        }
    }
    // The threshold, dashed
    if (page->threshold != 0) {
        int32_t y = y_of(page->threshold);

        for (int32_t x = WIDGET_SAFE; x < (WIDGET_SAFE + (SCAN_VIEW_BINS * BAR)); x += 6) {
            draw_fill_rect(x, y, 3, 1, THEME_COLOUR_WARNING);
        }
        snprintf(label, sizeof(label), "%d", page->threshold); // its value at its right end, over it
        draw_text(WIDGET_SAFE + (SCAN_VIEW_BINS * BAR), y - font_roboto12.line_height, label, &font_roboto12,
                  FONT_ALIGN_RIGHT, THEME_COLOUR_WARNING);
    }
    // Where it stands on a signal: a line in the receive colour
    if (stop >= 0) {
        draw_fill_rect(WIDGET_SAFE + (stop * BAR), BARS_TOP, 1, BARS_BOT - BARS_TOP, THEME_COLOUR_RX);
    }
    // The cursor: a line with a triangle on top
    if (cursor >= 0) {
        int32_t cx = WIDGET_SAFE + (cursor * BAR);

        draw_fill_rect(cx, BARS_TOP, 1, BARS_BOT - BARS_TOP, THEME_COLOUR_TEXT);
        for (int r = 0; r < 5; r++) {
            draw_fill_rect(cx - (4 - r), BARS_TOP - 6 + r, (2 * (4 - r)) + 1, 1, THEME_COLOUR_TEXT);
        }
        // its frequency beside it at the top of the bars (right of it, left near the right edge)
        if (page->cursor_label != NULL) {
            int32_t w = chip_width(ICONS_COUNT, page->cursor_label, &font_roboto17_bold);
            int32_t x = ((cx + 4 + w) <= (FB_WIDTH - WIDGET_SAFE)) ? (cx + 4) : (cx - 4 - w);

            chip_draw(x, BARS_TOP + 1, page->cursor_label, &font_roboto17_bold, THEME_COLOUR_TEXT, true);
        }
    }
}

static void draw_waterfall(const scan_view_t *v, int cursor, int stop)
{
    uint16_t row[SCAN_VIEW_BINS * BAR];
    uint16_t empty;
    int floor = floor_of(v->bins); // the pass going on: its colours from its own floor

    if (!fb_window_rows(WF_TOP, WF_TOP + WF_ROWS)) {
        return;
    }
    if (!lut_ready) {
        lut_make();
    }
    empty = lut[0]; // not filled yet: as the weakest signal, an empty waterfall
    for (int r = 0; r < WF_ROWS; r++) {
        int32_t y = WF_TOP + r;
        int pass = r / WF_ROW_PX; // 0: the one going on, then the finished ones, the newest first

        if (!fb_window_rows(y, y + 1)) {
            continue;
        }
        for (int i = 0; i < SCAN_VIEW_BINS; i++) {
            uint16_t colour;

            if (pass == 0) {
                colour = (v->bins[i] != 0) ? lut[level_of(v->bins[i], floor)] : empty;
            } else if (pass <= wf_count) {
                uint8_t pair = wf[(wf_head + (WF_PASSES - 1) - (pass - 1)) % (WF_PASSES - 1)][i / 2];

                colour = lut[(i & 1) ? (pair & 0x0F) : (pair >> 4)];
            } else {
                colour = empty;
            }
            row[i * BAR] = colour;
            row[(i * BAR) + 1] = colour;
        }
        if (stop >= 0) {
            row[stop * BAR] = theme_colour(THEME_COLOUR_RX);
        }
        if (cursor >= 0) {
            row[cursor * BAR] = theme_colour(THEME_COLOUR_WHITE);
        }
        fb_draw_row(WIDGET_SAFE, y, row, SCAN_VIEW_BINS * BAR);
    }
}

// No stop: the signals seen last (the newest first, in the receive colour), their strongest and how often
static void draw_recent(const scan_view_t *v, const scan_view_page_t *page)
{
    char where[40];
    char buffer[16];

    draw_text(WIDGET_SAFE, RECENT_Y, text(TEXT_SCAN_RECENT), &font_roboto14, FONT_ALIGN_LEFT,
              THEME_COLOUR_TEXT_LABEL);
    if (page->identified) {
        uint32_t frequency;
        int dbm;

        for (int i = 0; (i < SCAN_VIEW_RECENT_ROWS) && page->identified(i, &frequency, where, sizeof(where), &dbm);
             i++) {
            int32_t y = RECENT_ROW + (i * RECENT_PITCH);
            int32_t x;
            int32_t right = FB_WIDTH - WIDGET_SAFE;

            digit_entry_format_frequency(frequency, buffer, sizeof(buffer));
            draw_text(WIDGET_SAFE, y, buffer, &font_roboto17_bold, FONT_ALIGN_LEFT,
                      (i == 0) ? THEME_COLOUR_RX : THEME_COLOUR_TEXT);
            x = WIDGET_SAFE + font_text_width(&font_roboto17_bold, buffer) + 8;
            snprintf(buffer, sizeof(buffer), "%d", dbm);
            draw_text(right, y, buffer, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_LABEL);
            right -= font_text_width(&font_roboto17, buffer) + 6;
            draw_text_fitted(x, y, where, &font_roboto17, right - x, THEME_COLOUR_TEXT);
        }
        return;
    }
    for (int i = 0; (i < v->hit_count) && (i < SCAN_VIEW_RECENT_ROWS); i++) {
        const scan_hit_t *hit = &v->hits[i];
        int32_t y = RECENT_ROW + (i * RECENT_PITCH);

        if (page->hit_name) {
            page->hit_name(hit->value, where, sizeof(where));
        } else {
            digit_entry_format_frequency(hit->value, where, sizeof(where));
        }
        draw_text_fitted(WIDGET_SAFE, y, where, &font_roboto17_bold, 130,
                         (i == 0) ? THEME_COLOUR_RX : THEME_COLOUR_TEXT);
        snprintf(buffer, sizeof(buffer), "%d dBm", hit->dbm);
        draw_text(FB_WIDTH - WIDGET_SAFE - 36, y, buffer, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_LABEL);
        snprintf(buffer, sizeof(buffer), "x%u", (unsigned)hit->count);
        draw_text(FB_WIDTH - WIDGET_SAFE, y, buffer, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_LABEL);
    }
}

// Stopped on a signal: its frequency large (a channel: its name, the frequency right), the signal right above, then
// what is decoded there (a caller and its line; FM: chips)
static void draw_stop(const scan_view_t *v, const scan_view_page_t *page)
{
    char buffer[40];

    digit_entry_format_frequency(page->frequency, buffer, sizeof(buffer));
    if (page->name) {
        draw_text_fitted(WIDGET_SAFE, NAME_Y, page->name, &font_roboto24_bold, FB_WIDTH - (2 * WIDGET_SAFE) - 70,
                         THEME_COLOUR_TEXT);
        draw_text(WIDGET_SAFE, INFO_Y - INFO_PITCH, buffer, &font_roboto17, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_SECOND);
    } else {
        const freq_style_t *style = &FREQ_STYLE_CHANNEL;
        int32_t x = freq_text_draw(WIDGET_SAFE, BIG_Y, buffer, style, THEME_COLOUR_TEXT);

        draw_text(x + 4, BIG_Y + style->large->ascent - font_roboto14.ascent, "MHz", &font_roboto14, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_LABEL);
    }
    snprintf(buffer, sizeof(buffer), "%d dBm", page->dbm);
    draw_text(FB_WIDTH - WIDGET_SAFE, BIG_Y, buffer, &font_roboto17_bold, FONT_ALIGN_RIGHT,
              v->on_signal ? THEME_COLOUR_RX : THEME_COLOUR_TEXT_LABEL);

    if (page->info_title != NULL) {
        int32_t x = WIDGET_SAFE + font_text_width(&font_roboto17_bold, page->info_title);

        draw_text(WIDGET_SAFE, INFO_Y, page->info_title, &font_roboto17_bold, FONT_ALIGN_LEFT, THEME_COLOUR_RX);

        if (page->info_text != NULL) {
            draw_text_fitted(x + 8, INFO_Y, page->info_text, &font_roboto17, FB_WIDTH - WIDGET_SAFE - (x + 8),
                             THEME_COLOUR_TEXT_LABEL);
        }
        if (page->info_line != NULL) {
            draw_text_fitted(WIDGET_SAFE, INFO_Y + INFO_PITCH, page->info_line, &font_roboto17,
                             FB_WIDTH - (2 * WIDGET_SAFE), THEME_COLOUR_TEXT);
        }
    } else {
        int32_t x = WIDGET_SAFE;

        for (int i = 0; i < SCAN_VIEW_CHIPS; i++) {
            if (page->chips[i] != NULL) {
                x = chip_draw(x, INFO_Y + 2, page->chips[i], &font_roboto17, THEME_COLOUR_TEXT, false);
            }
        }
    }
}

void scan_view_draw(const scan_view_t *v, const scan_view_page_t *page)
{
    int cursor = bin_of(v, page->cursor);
    int stop = (page->stop != 0) ? bin_of(v, page->stop) : -1;

    header_line_draw(HEADER_LINE_Y, page->left, page->right);
    draw_bars(v, page, cursor, stop);
    draw_waterfall(v, cursor, stop);
    if (!fb_window_rows(RECENT_Y, FB_HEIGHT)) {
        return;
    }
    if (page->stop != 0) {
        draw_stop(v, page);
    } else {
        draw_recent(v, page);
    }
}
