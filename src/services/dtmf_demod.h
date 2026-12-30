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

// DTMF symbols found in FM audio (8 kHz, the discriminator's, aprs_radio.c), as mdc_rx.c shows them. No hardware: it
// builds on a PC too
#ifndef DM32_DTMF_DEMOD_H
#define DM32_DTMF_DEMOD_H

#include <stdint.h>

#define DTMF_DEMOD_N     192 // the window: 24 ms
#define DTMF_DEMOD_TONES 8

typedef struct {
    int16_t ring[DTMF_DEMOD_N]; // the last samples, high-passed
    uint8_t at;
    uint8_t fill;               // samples since the last window taken
    uint8_t tone;               // the window's next tone to look at, DTMF_DEMOD_TONES: all done
    int16_t window[DTMF_DEMOD_N];
    int64_t all;                // the window's whole power
    int64_t power[DTMF_DEMOD_TONES];
    int32_t x1, x2, y1, y2;     // the high-pass
    char last;                  // the last window's symbol (0: none)
    char out;                   // the symbol given for the tones going on
    uint8_t missed;             // windows without it since
    void (*found)(char symbol);
} dtmf_demod_t;

void dtmf_demod_init(dtmf_demod_t *d, void (*found)(char symbol));
void dtmf_demod_samples(dtmf_demod_t *d, const int16_t *x, int n);

#endif
