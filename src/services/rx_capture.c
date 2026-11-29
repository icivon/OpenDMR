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
 * OpenDMR, service (debug): the received AMBE frames to the data flash (rx_capture.h). The decoder puts each frame into
 * a small RAM ring (64 frames, 1.3 s); a low priority task programs them a page at a time (256 bytes, about 1 ms)
 * onto a sector of the debug area erased beforehand (debug_log_take_sector(), flash_program_raw()): the next sector is
 * taken and erased when one starts, so no erase (up to 0.4 s) comes between the frames. 1 s after the last frame (the
 * end of a call) what is in the ring is programmed too; the rest of that page is programmed later (onto its erased
 * bytes). The HR_C7000 task never waits for the flash: a full ring drops the frame (rx_capture_dropped).
 */

#include "rx_capture.h"

#ifdef RX_CAPTURE // make RX_CAPTURE=1

#include <stdbool.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "flash.h"
#include "debug_log.h"

#define RECORD_SIZE   16
#define RING          64 // frames: 1.3 s of voice, a power of two
#define IDLE_FLUSH_MS 1000
#define TASK_PRIORITY 1
#define SEQ_MASK      0xFFFFFFUL // 3 bytes

static uint8_t ring[RING][RECORD_SIZE];
static volatile uint32_t head;  // frames put in (the decoder's)
static volatile uint32_t tail;  // frames programmed (the task's)
static volatile TickType_t last_frame;
static uint32_t seq;
static uint8_t call;
static uint32_t sector;         // the sector being filled (raw address), 0: none yet
static uint32_t next_sector;    // the next one, taken and erased already
static uint32_t write_at;       // where the next frame goes in sector
uint32_t rx_capture_dropped;    // read over the cable (tools/debug/rx_capture.py)
uint32_t rx_capture_written;    // sectors started

static TaskHandle_t task;
static StaticTask_t task_tcb;
static StackType_t task_stack[256];

void rx_capture_new_call(void)
{
    call++;
}

void rx_capture_frame(const uint8_t ambe[9], int kind)
{
    uint32_t ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    bool wake;

    if (task == NULL) {
        return;
    }
    taskENTER_CRITICAL();
    if ((head - tail) >= RING) {
        rx_capture_dropped++; // the flash fell 1.3 s behind
        taskEXIT_CRITICAL();
        return;
    }
    uint8_t *r = ring[head % RING];

    r[0] = seq & 0xFF;
    r[1] = (seq >> 8) & 0xFF;
    r[2] = (seq >> 16) & 0xFF;
    seq = (seq + 1) & SEQ_MASK;
    r[3] = ms & 0xFF;
    r[4] = (ms >> 8) & 0xFF;
    memcpy(r + 5, ambe, 9);
    r[14] = (uint8_t)kind;
    r[15] = call;
    head++;
    last_frame = xTaskGetTickCount();
    wake = (((head - tail) * RECORD_SIZE) >= (FLASH_PAGE_SIZE - (write_at % FLASH_PAGE_SIZE))); // a page's worth
    taskEXIT_CRITICAL();
    if (wake) {
        xTaskNotifyGive(task);
    }
}

// A sector of the debug area taken, erased, its head programmed: its raw address, 0: none
static uint32_t prepare_sector(void)
{
    uint8_t h[DEBUG_SECTOR_HEAD];
    uint32_t address = debug_log_take_sector('C', h);

    if ((address == 0) || !flash_erase_sector_raw(address) || !flash_program_raw(address, h, sizeof(h))) {
        return 0;
    }
    rx_capture_written++;
    return address;
}

// The frames waiting, programmed up to the end of the current page: false when there was nothing to do
static bool program_some(void)
{
    uint32_t waiting = head - tail;
    uint32_t n;

    if (waiting == 0) {
        return false;
    }
    if ((sector == 0) || (write_at >= (sector + FLASH_SECTOR_SIZE))) {
        sector = (next_sector != 0) ? next_sector : prepare_sector();
        next_sector = prepare_sector(); // ahead: no erase when this one is full
        if (sector == 0) {
            tail += waiting; // no flash: the frames dropped
            rx_capture_dropped += waiting;
            return false;
        }
        write_at = sector + DEBUG_SECTOR_HEAD;
    }
    n = (FLASH_PAGE_SIZE - (write_at % FLASH_PAGE_SIZE)) / RECORD_SIZE; // to the page's end
    n = (waiting < n) ? waiting : n;
    n = ((RING - (tail % RING)) < n) ? (RING - (tail % RING)) : n; // to the ring's end
    (void)flash_program_raw(write_at, ring[tail % RING], n * RECORD_SIZE);
    write_at += n * RECORD_SIZE;
    tail += n; // the slots free for the decoder only now
    return true;
}

static void capture_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(IDLE_FLUSH_MS / 2));
        // a page's worth waiting, or the call over: programmed
        while ((((head - tail) * RECORD_SIZE) >= (FLASH_PAGE_SIZE - (write_at % FLASH_PAGE_SIZE))) ||
               ((head != tail) && ((xTaskGetTickCount() - last_frame) >= pdMS_TO_TICKS(IDLE_FLUSH_MS)))) {
            if (!program_some()) {
                break;
            }
        }
    }
}

void rx_capture_start(void)
{
    task = xTaskCreateStatic(capture_task, "capture", sizeof(task_stack) / sizeof(task_stack[0]), NULL,
                             TASK_PRIORITY, task_stack, &task_tcb);
}

#endif // RX_CAPTURE
