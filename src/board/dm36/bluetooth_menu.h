/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 * DM36 adaptation by BG2LNY
 *
 * DM-36 only: Bluetooth menu strings and tables.
 *
 * These text ids are deliberately outside the generated text_en[] table: DM-32 must not gain a single byte
 * from the Bluetooth menu. text() routes ids >= TEXT_COUNT to bluetooth_menu_text() only on DM-36.
 */

#ifndef DM36_BLUETOOTH_MENU_H
#define DM36_BLUETOOTH_MENU_H

#include "list_screen.h"
#include "text.h"

#define BT_TEXT_MENU           ((text_id_t)(TEXT_COUNT + 1))
#define BT_TEXT_SWITCH         ((text_id_t)(TEXT_COUNT + 2))
#define BT_TEXT_MODE           ((text_id_t)(TEXT_COUNT + 3))
#define BT_TEXT_NAME           ((text_id_t)(TEXT_COUNT + 4))
#define BT_TEXT_ADDRESS        ((text_id_t)(TEXT_COUNT + 5))
#define BT_TEXT_DEVICES        ((text_id_t)(TEXT_COUNT + 6))
#define BT_TEXT_INFO           ((text_id_t)(TEXT_COUNT + 7))
#define BT_TEXT_ACTIVE         ((text_id_t)(TEXT_COUNT + 8))
#define BT_TEXT_PASSIVE        ((text_id_t)(TEXT_COUNT + 9))
#define BT_TEXT_VERSION        ((text_id_t)(TEXT_COUNT + 10))
#define BT_TEXT_LINK           ((text_id_t)(TEXT_COUNT + 11))
#define BT_TEXT_LOCAL_NAME     ((text_id_t)(TEXT_COUNT + 12))
#define BT_TEXT_LOCAL_ADDR     ((text_id_t)(TEXT_COUNT + 13))
#define BT_TEXT_LAST_EVENT     ((text_id_t)(TEXT_COUNT + 14))
#define BT_TEXT_CONNECTED      ((text_id_t)(TEXT_COUNT + 15))
#define BT_TEXT_IDLE           ((text_id_t)(TEXT_COUNT + 16))
#define BT_TEXT_NO_DEVICES     ((text_id_t)(TEXT_COUNT + 17))
#define BT_TEXT_SAVING         ((text_id_t)(TEXT_COUNT + 18))
#define BT_TEXT_PAIR           ((text_id_t)(TEXT_COUNT + 19))
#define BT_TEXT_PIN            ((text_id_t)(TEXT_COUNT + 20))
#define BT_TEXT_AUDIO          ((text_id_t)(TEXT_COUNT + 21))
#define BT_TEXT_PTT            ((text_id_t)(TEXT_COUNT + 22))
#define BT_TEXT_SPK_GAIN       ((text_id_t)(TEXT_COUNT + 23))
#define BT_TEXT_MIC_GAIN       ((text_id_t)(TEXT_COUNT + 24))
#define BT_TEXT_SPK_BOTH       ((text_id_t)(TEXT_COUNT + 25))
#define BT_TEXT_MIC_BT_ONLY    ((text_id_t)(TEXT_COUNT + 26))
#define BT_TEXT_PTT_VOX        ((text_id_t)(TEXT_COUNT + 27))
#define BT_TEXT_PTT_SCAN       ((text_id_t)(TEXT_COUNT + 28))
#define BT_TEXT_PTT_CONNECT    ((text_id_t)(TEXT_COUNT + 29))
#define BT_TEXT_PTT_DISCONNECT ((text_id_t)(TEXT_COUNT + 30))
#define BT_TEXT_PTT_BATTERY    ((text_id_t)(TEXT_COUNT + 31))
#define BT_TEXT_DISCONNECT     ((text_id_t)(TEXT_COUNT + 32))
#define BT_TEXT_SEARCHING      ((text_id_t)(TEXT_COUNT + 33))
#define BT_TEXT_HEADSET_LINK   ((text_id_t)(TEXT_COUNT + 34))
#define BT_TEXT_PTT_LINK       ((text_id_t)(TEXT_COUNT + 35))
#define BT_TEXT_PIN_CODE       ((text_id_t)(TEXT_COUNT + 36))
#define BT_TEXT_AUTO_CONNECT   ((text_id_t)(TEXT_COUNT + 37))
#define BT_TEXT_AUDIO_NAME     ((text_id_t)(TEXT_COUNT + 38))
#define BT_TEXT_ANALOG_GAIN    ((text_id_t)(TEXT_COUNT + 39))
#define BT_TEXT_ROLE           ((text_id_t)(TEXT_COUNT + 40))
#define BT_TEXT_DISCOVERABLE   ((text_id_t)(TEXT_COUNT + 41))
#define BT_TEXT_REFRESH        ((text_id_t)(TEXT_COUNT + 42))
#define BT_TEXT_PTT_BIND       ((text_id_t)(TEXT_COUNT + 43))
#define BT_TEXT_PHONE          ((text_id_t)(TEXT_COUNT + 44))
#define BT_TEXT_ANSWER         ((text_id_t)(TEXT_COUNT + 45))
#define BT_TEXT_HANGUP         ((text_id_t)(TEXT_COUNT + 46))
#define BT_TEXT_REDIAL         ((text_id_t)(TEXT_COUNT + 47))
#define BT_TEXT_VOICE_ASSIST   ((text_id_t)(TEXT_COUNT + 48))
#define BT_TEXT_PLAY           ((text_id_t)(TEXT_COUNT + 49))
#define BT_TEXT_PAUSE          ((text_id_t)(TEXT_COUNT + 50))
#define BT_TEXT_STOP           ((text_id_t)(TEXT_COUNT + 51))
#define BT_TEXT_PREV           ((text_id_t)(TEXT_COUNT + 52))
#define BT_TEXT_NEXT           ((text_id_t)(TEXT_COUNT + 53))
#define BT_TEXT_MAINTENANCE    ((text_id_t)(TEXT_COUNT + 54))
#define BT_TEXT_RESTART        ((text_id_t)(TEXT_COUNT + 55))
#define BT_TEXT_FACTORY_RESET  ((text_id_t)(TEXT_COUNT + 56))

const char *bluetooth_menu_text(text_id_t id);
extern const ui_list_t bluetooth_menu;

#endif
