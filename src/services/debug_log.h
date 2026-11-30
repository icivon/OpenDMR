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

#ifndef DM32_DEBUG_LOG_H
#define DM32_DEBUG_LOG_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

// The debug log (debug_log.c): lines of text printed into the data flash where something fails, kept through power
// offs, for a radio's owner to send us (tools/debug/debug_log.py). Each line: [seconds since the start] file:line text
//
// The debug area: a ring of sectors below the window, the newest over the oldest, shared with the AMBE capture of a
// test build (rx_capture.c). Each sector starts with 16 bytes: "ODLG", its number (4, LE), what it holds ('T' text,
// 'C' capture). It was erased on the two DM-32s checked; on others it may hold stock data, which this firmware does
// not use: a sector without the mark is taken as free
#define DEBUG_AREA_BASE    0x68C000
#define DEBUG_AREA_SECTORS 80 // to 0x6DC000
#define DEBUG_SECTOR_HEAD  16

void debug_log_init(void);  // after flash_init(): the ring found, the log task made
void debug_log_start(void); // after systime_init() and datetime_init(): the start's lines (version, clock, reset)

// debug_log("format", ...): from any task, real time ones too (not an interrupt). The line is formatted here by a
// small formatter of our own (a few hundred bytes of stack, no vsnprintf()): %d %i %u %x %X %o %c %s %p %%, flags
// - 0 + space, a width, a precision (also .*), the l / ll / h / hh / z sizes; no floating point. Then it is only
// posted (never waiting; a full queue: dropped and counted), the log task writes it. A line is cut at 120 bytes
// The formatter alone: out filled (NUL ended, cut to size), its length returned
size_t debug_log_format(char *out, size_t size, const char *format, va_list args);
void debug_log_line(const char *file, int line, const char *format, ...) __attribute__((format(printf, 3, 4)));
#ifndef __FILE_NAME__
#define __FILE_NAME__ __FILE__
#endif
#define debug_log(...) debug_log_line(__FILE_NAME__, __LINE__, __VA_ARGS__)

// A whole sector of the ring for the capture: its head (DEBUG_SECTOR_HEAD bytes) put in head; the address to write the
// sector to (flash_write_sector_raw()), 0: none
uint32_t debug_log_take_sector(char kind, uint8_t *head);

#endif
