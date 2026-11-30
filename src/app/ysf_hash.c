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

#include "systime.h"
#include "ysf_hash.h"

#define YSF_HASH_TAP_MS 400 // the window for the second tap

#define SIDE_KEYS (UI_MODIFIER_SK1 | UI_MODIFIER_SK2)

static uint32_t first_ms; // 0: no tap waiting

void ysf_hash_cancel(void)
{
    first_ms = 0;
    ui_timer_stop();
}

ysf_hash_result_t ysf_hash_event(const ui_event_t *ev, bool ysf, bool scan_active, bool short_action)
{
    if (!ysf || scan_active) {
        return YSF_HASH_NO;
    }
    if (ev->type == UI_EVENT_TIMER) {
        if (first_ms == 0) {
            return YSF_HASH_NO;
        }
        first_ms = 0;
        return YSF_HASH_SINGLE;
    }
    // In the VFO # has no long press, so its short action fires on KEY_PRESS. Handle that before the generic press
    // branch below, which otherwise swallowed it and left the double tap dead.
    if (short_action && (ev->key == UI_KEY_HASH) && !ev->long_press && !(ev->modifiers & SIDE_KEYS)) {
        uint32_t now = systime_get_ms();

        if (first_ms && ((now - first_ms) <= YSF_HASH_TAP_MS)) {
            ysf_hash_cancel();
            return YSF_HASH_DOUBLE;
        }
        first_ms = now;
        ui_timer_start(YSF_HASH_TAP_MS);
        return YSF_HASH_WAIT;
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_LONG) || (ev->type == UI_EVENT_KEY_REPEAT) ||
        (ev->type == UI_EVENT_ROTARY)) {
        if (first_ms && (ev->key != UI_KEY_HASH)) {
            ysf_hash_cancel();
        }
        return YSF_HASH_NO;
    }
    return YSF_HASH_NO;
}
