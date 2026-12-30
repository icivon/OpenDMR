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

#ifndef DM32_MDC1200_H
#define DM32_MDC1200_H

#include <stdbool.h>
#include <stdint.h>

// MDC1200 (Motorola's 1200 baud FFSK signalling, the "brrp" of the old handhelds) single packets, ready for the
// FD6818's FFSK 1200 / 1800 Hz transmitter (trx_tx_fsk()): the preamble, the sync, the coded data
#define MDC1200_PACKET_SIZE 22

#define MDC1200_OP_EMERGENCY 0x00
#define MDC1200_OP_PTT_ID   0x01 // with MDC1200_ARG_PRE: at the start of a transmission; with _POST: at its end
#define MDC1200_ARG_PRE     0x80
#define MDC1200_ARG_POST    0x00

void mdc1200_encode(uint8_t packet[MDC1200_PACKET_SIZE], uint8_t op, uint8_t arg, uint16_t unit_id);

// Receiving (#472): the FD6818's FFSK receiver finds the sync (MDC1200_RX_SYNC: its last 4 bytes as they go on the air,
// either polarity) and gives the MDC1200_CODED_SIZE bytes after it as they came: in the polarity sent here, or
// inverted (mdc_rx.c tries both)
#define MDC1200_CODED_SIZE 14
extern const uint8_t MDC1200_RX_SYNC[4];

typedef struct {
    uint8_t op;
    uint8_t arg;
    uint16_t unit_id; // shown as 4 hex digits (our transmitter sends the DMR ID's last 4 digits that way)
} mdc1200_packet_t;

// The coded bytes after the sync to the packet: false when its CRC fails after the error correction
bool mdc1200_decode(const uint8_t coded[MDC1200_CODED_SIZE], mdc1200_packet_t *packet);

#endif
