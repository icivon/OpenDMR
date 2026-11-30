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

#ifndef DM32_YSF_HASH_H
#define DM32_YSF_HASH_H

#include <stdbool.h>

#include "ui.h"

// On a YSF home screen, two quick taps of # open the DTMF room entry instead of the DG-ID picker. The single tap's
// action is held back until the window expires, so it still works exactly as before when there is no second tap.
typedef enum {
    YSF_HASH_NO,     // not our event: let the screen handle it
    YSF_HASH_WAIT,   // first tap seen, the action is deferred
    YSF_HASH_SINGLE, // the window expired: do the single-tap action
    YSF_HASH_DOUBLE, // second tap: do the double-tap action
} ysf_hash_result_t;

// short_action: keymap_action(ev, screen) == KEYMAP_NUMBER_ENTRY, i.e. this is the event that would open the DG-ID
// picker. In the channel screen it is the # release (it has a long press); in the VFO it is the # press.
ysf_hash_result_t ysf_hash_event(const ui_event_t *ev, bool ysf, bool scan_active, bool short_action);
void ysf_hash_cancel(void);

#endif
