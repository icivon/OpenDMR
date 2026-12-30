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
 * OpenDMR, service: DTMF found in FM audio (dtmf_demod.h). The FD6818's own decoder took a symbol out of speech every
 * 3 - 8 s (#756) and gives nothing to tell them by. Here the power at the eight tones (Goertzel, a Hann window of 24 ms
 * every 8 ms) is held against all there is: a symbol is two tones, one of each group, that have most of the power
 * (PURITY), stand well over the other six (OVER) and are not too unlike (TWIST); two windows in a row the same. Speech
 * always has other harmonics beside them. The work is spread over the 8 ms, a tone every 1 ms: all at once it held up
 * the same samples' playback (aprs_radio.c), 9 underruns in 45 s. All in 32 bits: the CPU has no 64 bit product, each
 * one a call of the library's (as aprs_radio.c's fft()).
 *
 * The limits tried offline (2026-12-26): no symbol in 240 s of two synthetic voices; 40 ms tones and gaps, 1.5 % off
 * frequency, 360 Hz deviation a tone beside a CTCSS tone all found; 3.5 % off refused. The high-pass keeps the CTCSS
 * tone out of the whole power.
 */

#include <stdbool.h>
#include <string.h>
#include "dtmf_demod.h"

#define HOP        64 // samples: 8 ms
#define STEP       (HOP / DTMF_DEMOD_TONES) // samples a tone: 1 ms
#define PURITY_NUM 13 // the two tones' power, of all: 13 / 20
#define PURITY_DEN 20
#define OVER       16 // the weaker of the two over each other tone: 12 dB
#define TWIST      10 // the stronger over the weaker: 10 dB at most
#define END_WINDOWS 2 // without the symbol: its tones over, the same again is another

// 450 Hz, Butterworth, 2nd order, Q12
#define HP_B0 3189
#define HP_A1 (-6175)
#define HP_A2 2485

// 2 cos(2 pi f / 8000), Q12: 697, 770, 852, 941, 1209, 1336, 1477, 1633 Hz
static const int16_t COEF[DTMF_DEMOD_TONES] = {6995, 6739, 6425, 6055, 4768, 4081, 3271, 2329};
#define WINDOW_BITS 10 // the window's samples under 2^10: the Goertzel's state then under 2^18, times COEF under 2^31
static const char SYMBOLS[] = "123A456B789C*0#D";
// Hann's first half, Q15
static const int16_t HANN[DTMF_DEMOD_N / 2] = {
    0, 9, 35, 80, 142, 221, 318, 432, 564, 713, 879, 1061,
    1260, 1475, 1707, 1954, 2217, 2496, 2789, 3097, 3420, 3756, 4107, 4470,
    4846, 5235, 5636, 6049, 6472, 6907, 7351, 7806, 8270, 8742, 9223, 9712,
    10207, 10710, 11218, 11732, 12252, 12775, 13303, 13834, 14368, 14903, 15441, 15979,
    16518, 17057, 17595, 18132, 18667, 19199, 19728, 20254, 20776, 21292, 21804, 22309,
    22808, 23301, 23785, 24262, 24730, 25190, 25639, 26079, 26508, 26926, 27333, 27728,
    28110, 28480, 28837, 29181, 29510, 29826, 30126, 30412, 30683, 30938, 31178, 31401,
    31609, 31799, 31973, 32131, 32271, 32394, 32500, 32588, 32659, 32712, 32747, 32765,
};

void dtmf_demod_init(dtmf_demod_t *d, void (*found)(char symbol))
{
    memset(d, 0, sizeof(*d));
    d->found = found;
    d->tone = DTMF_DEMOD_TONES; // no window yet
}

static int64_t goertzel(const int16_t *y, int32_t coef)
{
    int32_t s1 = 0, s2 = 0;

    for (int i = 0; i < DTMF_DEMOD_N; i++) {
        int32_t s = y[i] + ((coef * s1) >> 12) - s2;

        s2 = s1;
        s1 = s;
    }
    return ((int64_t)s1 * s1) + ((int64_t)s2 * s2) - ((int64_t)((coef * s1) >> 12) * s2);
}

// The last samples taken as the next window, its tones' powers to be found
static void window_take(dtmf_demod_t *d)
{
    int32_t top = 0, all = 0;
    int shift = 15 - WINDOW_BITS; // Hann's 15 bits, and what brings the loudest sample under 2^WINDOW_BITS
    int at = d->at;               // the oldest sample

    for (int i = 0; i < DTMF_DEMOD_N; i++) {
        int32_t x = d->ring[i];

        top |= (x < 0) ? -x : x;
    }
    while (top != 0) {
        top >>= 1;
        shift++;
    }
    for (int i = 0; i < DTMF_DEMOD_N; i++) {
        int32_t w = HANN[(i < (DTMF_DEMOD_N / 2)) ? i : (DTMF_DEMOD_N - 1 - i)];
        int32_t y = (d->ring[at] * w) >> shift;

        if (++at == DTMF_DEMOD_N) {
            at = 0;
        }
        d->window[i] = (int16_t)y;
        all += y * y;
    }
    d->all = (int64_t)all * (DTMF_DEMOD_N / 3); // as the Goertzel power of one tone with all of it
    d->tone = 0;
}

// The lower group done: its best tone doesn't stand over its others, no symbol whatever the upper group has
static bool no_low_tone(const dtmf_demod_t *d)
{
    int64_t best = 0, next = 0;

    for (int k = 0; k < (DTMF_DEMOD_TONES / 2); k++) {
        if (d->power[k] > best) {
            next = best;
            best = d->power[k];
        } else if (d->power[k] > next) {
            next = d->power[k];
        }
    }
    return (next * OVER) >= best;
}

// The window's symbol, 0: none
static char window_symbol(const dtmf_demod_t *d)
{
    const int64_t *power = d->power;
    int low = 0, high = DTMF_DEMOD_TONES / 2;

    if (d->all == 0) {
        return 0;
    }
    for (int k = 1; k < DTMF_DEMOD_TONES; k++) {
        if (k < (DTMF_DEMOD_TONES / 2)) {
            low = (power[k] > power[low]) ? k : low;
        } else {
            high = (power[k] > power[high]) ? k : high;
        }
    }

    int64_t weak = (power[low] < power[high]) ? power[low] : power[high];
    int64_t strong = (power[low] < power[high]) ? power[high] : power[low];

    if ((((weak + strong) * PURITY_DEN) < (d->all * PURITY_NUM)) || (strong > (weak * TWIST))) {
        return 0;
    }
    for (int k = 0; k < DTMF_DEMOD_TONES; k++) {
        if ((k != low) && (k != high) && ((power[k] * OVER) >= weak)) {
            return 0;
        }
    }
    return SYMBOLS[(low * 4) + (high - (DTMF_DEMOD_TONES / 2))];
}

static void look(dtmf_demod_t *d, char symbol)
{
    if ((symbol != 0) && (symbol == d->last) && (symbol != d->out)) {
        d->out = symbol;
        d->found(symbol);
    }
    d->last = symbol;
    if ((symbol != 0) && (symbol == d->out)) {
        d->missed = 0;
    } else if ((d->out != 0) && (++d->missed >= END_WINDOWS)) {
        d->out = 0;
    }
}

// The window's next tone, after the last one its symbol
static void next_tone(dtmf_demod_t *d)
{
    d->power[d->tone] = goertzel(d->window, COEF[d->tone]);
    d->tone++;
    if ((d->tone == (DTMF_DEMOD_TONES / 2)) && no_low_tone(d)) {
        d->tone = DTMF_DEMOD_TONES;
        look(d, 0);
    } else if (d->tone == DTMF_DEMOD_TONES) {
        look(d, window_symbol(d));
    }
}

void dtmf_demod_samples(dtmf_demod_t *d, const int16_t *x, int n)
{
    for (int i = 0; i < n; i++) {
        int32_t v = x[i];
        // the state with 1 bit more; unsigned: the sum fits, a part of it may not
        int32_t y = (int32_t)(((uint32_t)HP_B0 * (uint32_t)((v - (2 * d->x1) + d->x2) * 2)) -
                              ((uint32_t)HP_A1 * (uint32_t)d->y1) - ((uint32_t)HP_A2 * (uint32_t)d->y2)) >> 12;

        d->x2 = d->x1;
        d->x1 = v;
        d->y2 = d->y1;
        d->y1 = y;
        y >>= 2; // half, an overshoot fits
        d->ring[d->at] = (int16_t)((y > 32767) ? 32767 : ((y < -32768) ? -32768 : y));
        if (++d->at == DTMF_DEMOD_N) {
            d->at = 0;
        }
        d->fill++;
        if (((d->fill % STEP) == 0) && (d->tone < DTMF_DEMOD_TONES)) {
            next_tone(d);
        }
        if (d->fill == HOP) {
            d->fill = 0;
            window_take(d);
        }
    }
}
