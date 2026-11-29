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
 * OpenDMR, service: the debug log (debug_log.h). A line is formatted by the task logging it (our small formatter:
 * little stack), posted to a queue, and written by the log task (low priority): the poster never waits for the flash.
 * Text is programmed onto erased flash, no erase: a sector is erased only when the ring comes to it. At the start:
 * the newest marked sector (the highest number) and the newest text sector are found, the text goes on at the text
 * sector's first erased byte (text has no 0xFF byte).
 */

#include <stdarg.h>
#include <string.h>
#include "FreeRTOS.h"
#include "semphr.h"
#include "queue.h"
#include "task.h"
#include "flash.h"
#include "systime.h"
#include "datetime.h"
#include "debug_log.h"

#define XSTRINGIFY(x) STRINGIFY(x)
#define STRINGIFY(x)  #x
#define LINE_LENGTH      120
#define QUEUE_LENGTH     16
#define TASK_PRIORITY    1
#define TASK_STACK_WORDS 256

typedef struct {
    uint8_t length;
    char text[LINE_LENGTH + 1]; // with its '\n'
} entry_t;

static uint32_t next_sector;  // the ring's next sector to take, 0 .. DEBUG_AREA_SECTORS - 1
static uint32_t next_number;  // its number
static uint32_t text_at;      // where the text goes on (raw address); 0: no text sector yet
static bool ready;
static StaticSemaphore_t mutex_buffer;
static SemaphoreHandle_t mutex;
static StaticQueue_t queue_buffer;
static uint8_t queue_storage[QUEUE_LENGTH * sizeof(entry_t)];
static QueueHandle_t queue;
static volatile uint32_t dropped; // lines not posted: the queue was full
static StaticTask_t task_tcb;
static StackType_t task_stack[TASK_STACK_WORDS];

static void log_task(void *arg);

static uint32_t sector_address(uint32_t s)
{
    return DEBUG_AREA_BASE + (s * FLASH_SECTOR_SIZE);
}

// A sector's head: its number and kind, false when it is not one of ours
static bool read_head(uint32_t s, uint32_t *number, char *kind)
{
    uint8_t h[DEBUG_SECTOR_HEAD];

    if (!flash_read_raw(sector_address(s), h, sizeof(h)) || (memcmp(h, "ODLG", 4) != 0)) {
        return false;
    }
    memcpy(number, &h[4], 4);
    *kind = (char)h[8];
    return true;
}

static void make_head(uint8_t *h, char kind)
{
    memset(h, 0, DEBUG_SECTOR_HEAD);
    memcpy(h, "ODLG", 4);
    memcpy(&h[4], &next_number, 4);
    h[8] = (uint8_t)kind;
}

// The next sector of the ring, its head made; the ring moves on
static uint32_t take(char kind, uint8_t *h)
{
    uint32_t address = sector_address(next_sector);

    make_head(h, kind);
    next_sector = (next_sector + 1) % DEBUG_AREA_SECTORS;
    next_number++;
    return address;
}

void debug_log_init(void)
{
    uint32_t newest = 0, newest_text = 0;
    int newest_at = -1, text_sector = -1;

    mutex = xSemaphoreCreateMutexStatic(&mutex_buffer);
    queue = xQueueCreateStatic(QUEUE_LENGTH, sizeof(entry_t), queue_storage, &queue_buffer);
    xTaskCreateStatic(log_task, "log", TASK_STACK_WORDS, NULL, TASK_PRIORITY, task_stack, &task_tcb);
    for (uint32_t s = 0; s < DEBUG_AREA_SECTORS; s++) {
        uint32_t number;
        char kind;

        if (!read_head(s, &number, &kind)) {
            continue;
        }
        if ((newest_at < 0) || (number > newest)) {
            newest = number;
            newest_at = (int)s;
        }
        if ((kind == 'T') && ((text_sector < 0) || (number > newest_text))) {
            newest_text = number;
            text_sector = (int)s;
        }
    }
    next_sector = (newest_at < 0) ? 0 : (((uint32_t)newest_at + 1) % DEBUG_AREA_SECTORS);
    next_number = (newest_at < 0) ? 1 : (newest + 1);
    text_at = 0;
    if (text_sector >= 0) {
        uint8_t chunk[64];
        uint32_t at = sector_address(text_sector) + DEBUG_SECTOR_HEAD;
        uint32_t end = sector_address(text_sector) + FLASH_SECTOR_SIZE;

        while ((at < end) && (text_at == 0) && flash_read_raw(at, chunk, sizeof(chunk))) {
            for (uint32_t i = 0; (i < sizeof(chunk)) && ((at + i) < end); i++) {
                if (chunk[i] == 0xFF) {
                    text_at = at + i;
                    break;
                }
            }
            at += sizeof(chunk);
        }
    }
    ready = true;
}

// Bytes onto the text, a new text sector taken (erased, its head written) when this one is full
static void put_text(const char *text, uint32_t length)
{
    while (length > 0) {
        uint32_t room;
        uint32_t n;

        if ((text_at == 0) || ((text_at % FLASH_SECTOR_SIZE) == 0)) {
            uint8_t h[DEBUG_SECTOR_HEAD];
            uint32_t address = take('T', h);

            if (!flash_erase_sector_raw(address) || !flash_program_raw(address, h, sizeof(h))) {
                text_at = 0;
                return;
            }
            text_at = address + DEBUG_SECTOR_HEAD;
        }
        room = FLASH_PAGE_SIZE - (text_at % FLASH_PAGE_SIZE); // within a page
        n = (length < room) ? length : room;
        if (!flash_program_raw(text_at, (const uint8_t *)text, n)) {
            return;
        }
        text_at += n;
        text += n;
        length -= n;
    }
}

static bool lock(void)
{
    if (!ready) {
        return false;
    }
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        xSemaphoreTake(mutex, portMAX_DELAY);
    }
    return true;
}

static void unlock(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        xSemaphoreGive(mutex);
    }
}

// ---- the formatter (printf's integer and text conversions)

typedef struct {
    char *at;
    char *end; // the last byte kept for the NUL
} out_t;

static void out_char(out_t *o, char c)
{
    if (o->at < o->end) {
        *o->at++ = c;
    }
}

static void out_pad(out_t *o, char c, int n)
{
    while (n-- > 0) {
        out_char(o, c);
    }
}

// value in base 10, 8 or 16; negative: with '-'
static void out_number(out_t *o, unsigned long long value, bool negative, unsigned base, bool upper, char sign,
                       int width, int precision, bool left, bool zero)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char buffer[24];
    int n = 0;
    int extra;

    do {
        buffer[n++] = digits[value % base];
        value /= base;
    } while (value != 0);
    if ((precision == 0) && (n == 1) && (buffer[0] == '0')) {
        n = 0; // printf("%.0d", 0): nothing
    }
    if (negative) {
        sign = '-';
    }
    extra = ((precision > n) ? (precision - n) : 0) + (sign ? 1 : 0);
    if (!left && !(zero && (precision < 0))) {
        out_pad(o, ' ', width - n - extra);
    }
    if (sign) {
        out_char(o, sign);
    }
    if (!left && zero && (precision < 0)) {
        out_pad(o, '0', width - n - extra);
    }
    out_pad(o, '0', precision - n);
    while (n > 0) {
        out_char(o, buffer[--n]);
    }
}

size_t debug_log_format(char *out, size_t size, const char *format, va_list args)
{
    out_t o = {out, out + ((size > 0) ? (size - 1) : 0)};

    if (size == 0) {
        return 0;
    }
    while (*format) {
        char *start;
        bool left = false;
        bool zero = false;
        char sign = 0;
        int width = 0;
        int precision = -1;
        int size_mod = 0; // -2 hh, -1 h, 1 l, 2 ll, 3 z
        char c;

        if (*format != '%') {
            out_char(&o, *format++);
            continue;
        }
        format++;
        for (;; format++) {
            if (*format == '-') {
                left = true;
            } else if (*format == '0') {
                zero = true;
            } else if ((*format == '+') || (*format == ' ')) {
                sign = (sign == '+') ? '+' : *format;
            } else if (*format != '#') {
                break;
            }
        }
        if (*format == '*') {
            width = va_arg(args, int);
            if (width < 0) {
                left = true;
                width = -width;
            }
            format++;
        }
        while ((*format >= '0') && (*format <= '9')) {
            width = (width * 10) + (*format++ - '0');
        }
        if (*format == '.') {
            format++;
            precision = 0;
            if (*format == '*') {
                precision = va_arg(args, int);
                format++;
            }
            while ((*format >= '0') && (*format <= '9')) {
                precision = (precision * 10) + (*format++ - '0');
            }
        }
        while ((*format == 'l') || (*format == 'h') || (*format == 'z') || (*format == 'j') || (*format == 't')) {
            size_mod = (*format == 'l') ? ((size_mod == 1) ? 2 : 1)
                     : (*format == 'h') ? ((size_mod == -1) ? -2 : -1)
                     : 3;
            format++;
        }
        c = *format ? *format++ : '\0';
        start = o.at;
        switch (c) {
            case 'd':
            case 'i': {
                long long v = (size_mod == 2) ? va_arg(args, long long)
                            : (size_mod == 1) ? va_arg(args, long)
                            : (size_mod == 3) ? (long long)va_arg(args, ptrdiff_t)
                            : va_arg(args, int);

                if (size_mod == -1) {
                    v = (short)v;
                } else if (size_mod == -2) {
                    v = (signed char)v;
                }
                out_number(&o, (v < 0) ? (0ULL - (unsigned long long)v) : (unsigned long long)v, v < 0, 10, false,
                           sign, width, precision, left, zero);
                break;
            }
            case 'u':
            case 'x':
            case 'X':
            case 'o': {
                unsigned long long v = (size_mod == 2) ? va_arg(args, unsigned long long)
                                     : (size_mod == 1) ? va_arg(args, unsigned long)
                                     : (size_mod == 3) ? va_arg(args, size_t)
                                     : va_arg(args, unsigned int);

                if (size_mod == -1) {
                    v = (unsigned short)v;
                } else if (size_mod == -2) {
                    v = (unsigned char)v;
                }
                out_number(&o, v, false, (c == 'u') ? 10 : ((c == 'o') ? 8 : 16), c == 'X', 0, width, precision,
                           left, zero);
                break;
            }
            case 'p':
                out_char(&o, '0');
                out_char(&o, 'x');
                out_number(&o, (uintptr_t)va_arg(args, void *), false, 16, false, 0, width - 2, precision, left,
                           zero);
                break;
            case 'c':
                if (!left) {
                    out_pad(&o, ' ', width - 1);
                }
                out_char(&o, (char)va_arg(args, int));
                break;
            case 's': {
                const char *text = va_arg(args, const char *);
                int n = 0;

                if (!text) {
                    text = "(null)";
                }
                while (text[n] && ((precision < 0) || (n < precision))) {
                    n++;
                }
                if (!left) {
                    out_pad(&o, ' ', width - n);
                }
                for (int i = 0; i < n; i++) {
                    out_char(&o, text[i]);
                }
                break;
            }
            case '%':
                out_char(&o, '%');
                break;
            default: // unknown (a float: not here): shown as it was written
                out_char(&o, '%');
                if (c) {
                    out_char(&o, c);
                }
                break;
        }
        if (left) {
            out_pad(&o, ' ', width - (int)(o.at - start)); // left aligned: padded after
        }
    }
    *o.at = '\0';
    return (size_t)(o.at - out);
}

static size_t format_to(char *out, size_t size, const char *format, ...)
{
    va_list args;
    size_t n;

    va_start(args, format);
    n = debug_log_format(out, size, format, args);
    va_end(args);
    return n;
}

void debug_log_line(const char *file, int line, const char *format, ...)
{
    entry_t e;
    uint32_t ms = systime_get_ms();
    va_list args;
    size_t n;

    if (!queue) {
        return;
    }
    n = format_to(e.text, LINE_LENGTH, "[%lu.%03lu] %s:%d ", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000),
                  file, line);
    va_start(args, format);
    n += debug_log_format(&e.text[n], LINE_LENGTH - n, format, args);
    va_end(args);
    for (size_t i = 0; i < n; i++) {
        if (((uint8_t)e.text[i] == 0xFF) || (e.text[i] == '\n')) {
            e.text[i] = ' '; // 0xFF is erased flash, a line is one line
        }
    }
    e.text[n++] = '\n';
    e.length = (uint8_t)n;
    if (xQueueSend(queue, &e, 0) != pdPASS) {
        dropped++;
    }
}

static void write_entry(const entry_t *e)
{
    if (lock()) {
        put_text(e->text, e->length);
        unlock();
    }
}

static void log_task(void *arg)
{
    entry_t e;
    uint32_t reported = 0;

    (void)arg;
    for (;;) {
        if (xQueueReceive(queue, &e, portMAX_DELAY) == pdPASS) {
            write_entry(&e);
        }
        if (dropped != reported) {
            uint32_t now = dropped;

            debug_log("%lu lines dropped (the queue was full)", (unsigned long)(now - reported));
            reported = now;
        }
    }
}

void debug_log_start(void)
{
#if defined(GITVERSION)
    const char *version = XSTRINGIFY(GITVERSION);
#else
    const char *version = "?";
#endif

    debug_log("start: OpenDMR %s built %s %s", version, __DATE__, __TIME__);
    if (datetime_is_valid()) {
        datetime_fields_t t;

        datetime_to_fields(datetime_now(), &t);
        debug_log("clock: %04u-%02u-%02u %02u:%02u:%02u UTC", t.year, t.month, t.day, t.hour, t.minute, t.second);
    } else {
        debug_log("clock: not set");
    }
    if (systime_last_reset[0] != 0) {
        debug_log("the last start was a reset of ours: what 0x%lx, %08lx %08lx %08lx %08lx",
                  (unsigned long)systime_last_reset[1], (unsigned long)systime_last_reset[2],
                  (unsigned long)systime_last_reset[3], (unsigned long)systime_last_reset[4],
                  (unsigned long)systime_last_reset[5]);
    }
}

uint32_t debug_log_take_sector(char kind, uint8_t *head)
{
    uint32_t address;

    if (!lock()) {
        return 0;
    }
    address = take(kind, head);
    if ((text_at != 0) && ((text_at - (text_at % FLASH_SECTOR_SIZE)) == address)) {
        text_at = 0; // the ring came round to the text sector: the text goes on in a new one
    }
    unlock();
    return address;
}
