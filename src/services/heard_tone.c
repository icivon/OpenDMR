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
 * OpenDMR, service: the tone an FM signal carries (heard_tone.h, #747). A tone counts when two readings in a row give
 * it; it stays until the signal is gone or another one is read as well.
 */

#include "FreeRTOS.h"
#include "task.h"
#include "codeplug.h"
#include "radio_internal.h"
#include "tones.h"
#include "trx.h"
#include "heard_tone.h"

#define READ_MS 200 // the chip's time for a reading (radio_detect.c)

static bool scanning;
static TickType_t read_at;
static uint16_t last = CODEPLUG_CSS_NONE; // the last reading
static volatile uint16_t heard = CODEPLUG_CSS_NONE;

void heard_tone_pass(bool on)
{
    if (!on) {
        if (scanning) {
            scanning = false;
            if (rs.channel.rx_tone == CODEPLUG_CSS_NONE) { // else its tone squelch is set there already
                trx_css_scan(false);
            }
        }
        heard = CODEPLUG_CSS_NONE;
        return;
    }
    if (!scanning) {
        scanning = true;
        last = CODEPLUG_CSS_NONE;
        read_at = xTaskGetTickCount();
        trx_css_scan(true);
        return;
    }
    if ((xTaskGetTickCount() - read_at) < pdMS_TO_TICKS(READ_MS)) {
        return;
    }
    read_at = xTaskGetTickCount();

    uint16_t tone = tones_standard(trx_css_scan_read());

    if ((tone != CODEPLUG_CSS_NONE) && (tone == last) && (tone != heard)) {
        heard = tone;
        post_signal(); // the screens
    }
    last = tone;
}

uint16_t heard_tone(void)
{
    return heard;
}
