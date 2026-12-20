/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 * Redistribution and use: see LICENSE (BSD-style, non-commercial without written permission).
 *
 * Board selection. BUILD=dm36 selects the DM-36 map; the default is DM-32UV.
 * All board-specific values live in this directory; no other source file needs
 * a per-board #if. Including hw.h pulls this in automatically.
 */

#ifndef BOARD_H
#define BOARD_H

#if defined(BOARD_DM36)
#include "board_dm36.h"
#else
#include "board_dm32.h"
#endif

/* Board hooks with DM-32 defaults. DM-36 overrides them in board_dm36.h, so
 * the shared .c files need only a one-line call and upstream merges stay small. */
#ifndef BOARD_BEEP_PATH_AF_OUT
#define BOARD_BEEP_PATH_AF_OUT(on, carrier) ((void)0)
#endif
#ifndef BOARD_AMP_START_MS
#define BOARD_AMP_START_MS 10 // measured 2026-12-09: a 600 ms tone plays whole and as loud with 0 - 75 ms
#endif
#ifndef BOARD_PATH_SETTLE_MS
#define BOARD_PATH_SETTLE_MS 10
#endif
/* The receive DAC (GCR_DACL) headroom: the calibrated line-out gain less this many dB. The DM-36's factory
 * value was measured too hot (aa65e8b): the DAC and amplifier floor came up with it, heard as a hiss under
 * every prompt and under the digital voice. */
#ifndef BOARD_RX_DAC_ATTENUATION_DB
#define BOARD_RX_DAC_ATTENUATION_DB 0
#endif
/* Called at the end of backlight_set_percent(). On the DM-36 the backlight's IO_DIPLEX0 bit 17 sits inside the
 * range the stock UART2 routing clears; the hook re-asserts the UART2 pads after every brightness change. */
#ifndef BOARD_BACKLIGHT_CHANGED
#define BOARD_BACKLIGHT_CHANGED() ((void)0)
#endif
#ifndef BOARD_AMP_STOP_MS
#define BOARD_AMP_STOP_MS 20
#endif
#ifndef BOARD_CPS_REPLY_OUT
#define BOARD_CPS_REPLY_OUT(data, length) ((void)0)
#endif
#ifndef BOARD_VOLUME_ZERO_RAW
#define BOARD_VOLUME_ZERO_RAW 0
#endif
/* RSSI (FD6818 register 0x67, raw = register >> 1): dBm at the chip input = raw - 160 per the programming guide.
 * The board's front end adds gain; the offset below turns a raw reading into antenna-referred dBm. The DM-32's
 * 7 dB (UHF) / 17 dB (VHF) allowance is the default; the DM-36 overrides it in board_dm36.h. */
#ifndef BOARD_RSSI_DBM_OFFSET_UHF
#define BOARD_RSSI_DBM_OFFSET_UHF 167
#endif
#ifndef BOARD_RSSI_DBM_OFFSET_VHF
#define BOARD_RSSI_DBM_OFFSET_VHF 177
#endif

/* Boards without LEFT / RIGHT may add their own keys for changing a value on
 * list-like screens. The default keeps the DM-32 code path byte-for-byte. */
#ifndef BOARD_IS_EXTRA_VALUE_CHANGE_KEY
#define BOARD_IS_EXTRA_VALUE_CHANGE_KEY(key) (0)
#define BOARD_EXTRA_VALUE_CHANGE_STEP(key)   (0)
#endif

#endif
