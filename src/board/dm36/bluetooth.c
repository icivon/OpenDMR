/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 * DM36 adaptation by BG2LNY
 *
 * OpenDMR, service: the DM-36 LytLink Bluetooth module (UART2, 115200 8N1).
 *
 * Extracted from the stock DM36.NRFB.01.026 firmware (strings 0x030ba948-0x030bab90, code 0x03061a2c/
 * 0x030624e4/0x03062764; UART2 base 0x14090000, divisor (clock_apb>>4)/115200):
 *
 *   Commands (module <- radio):
 *     AT+VER?   AT+LENAME?/AT+LENAME=  AT+PIN?/AT+PIN=  AT+DNAME?/AT+DNAME=
 *     AT+AGHF?  AT+AGHF=0/1 (AG / HF ROLE, not an audio switch)
 *     AT+AUTOCONN?/AT+AUTOCONN=  AT+HFDISCOVER?/AT+HFDISCOVER=
 *     AT+SCAN=0/1/2  AT+CONN=<addr>  AT+DISC=<addr>
 *     AT+LESCAN=1/2/<macaddr>  AT+LEDISC=<addr>  AT+PTTBATT?
 *     AT+AUDIO=0/1  AT+SPKEN=0/1  AT+MICEN=0/1
 *     AT+SPKGAIN=  AT+MICGAIN=  AT+HFMICGAIN=
 *     HF slave: AT+HFANSWER=1 AT+HFHANGUP=1 AT+LASTNO=1 AT+HFBVRA=1 AT+HFPALY=1
 *               AT+HFPAUSE=1 AT+HFSTOP=1 AT+HFPREV=1 AT+HFNEXT=1 AT+HFVGSM=15
 *     AT+DATA=00,<n>  AT+ADATA=00/01,<n>  (transparent CPS frames)
 *     AT+Z=1 (restart)  AT+Z=2 (factory reset)
 *
 *   Unsolicited (radio <- module):
 *     READY  CONN  DISC  SCAN:<MAC>,<COD>,<RSSI>,<NAME>  HOSTDEVICE  PTTKEY  PTTBATT  HFREQ
 *     VER:  LENAME:  PIN:  DNAME:  +DATA:00  +ADATA:00/01
 *
 * The analog speaker/mic routing between the radio and the module is wired on the PCB; this service
 * only controls the module's own channels (SPKEN/MICEN/AUDIO).  Only the DM-36 build has this hardware.
 */

#include "board.h"

#if defined(BOARD_DM36)

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "hal.h"
#include "bluetooth.h"
#include "bluetooth_menu.h"
#include "uart2_dm36.h"
#include "cable_link.h"
#include "custom_data.h"
#include "ui.h"
#include "list_screen.h"
#include "widgets.h"

#define BT_UART_BAUD        115200
#define BT_RX_LINE          160
#define BT_NAME_SIZE        16
#define BT_DNAME_SIZE       21
#define BT_PIN_SIZE         17
#define BT_MAC_SIZE         13
#define BT_MAX_DEVICES      8
#define BT_SETTINGS_TYPE    0x42544C54UL // "BTLT"
#define BT_CONFIG_MAGIC     0x42544332UL // "BTC2"

typedef struct {
    uint32_t magic;
    uint8_t enabled;
    uint8_t spk_gain;
    uint8_t mic_gain;
    uint8_t hf_mic_gain;
    uint8_t spk_with_local;
    uint8_t mic_bt_only;
    uint8_t ptt_vox;
    uint8_t audio_role;
    uint8_t discoverable;
    uint8_t reserved;
    char name[BT_NAME_SIZE];
    char dname[BT_DNAME_SIZE];
    char pin[BT_PIN_SIZE];
    char ptt_mac[BT_MAC_SIZE];
} bt_config_t;

typedef struct {
    char address[BT_MAC_SIZE];
    char name[BT_DNAME_SIZE];
    int8_t rssi;
} bt_device_t;

/* CPS reply channels: DATA and the two ADATA directions. */
enum {
    CPS_CH_DATA = 0,
    CPS_CH_ADATA_TO_MASTER = 1,  // AT+ADATA=01, master -> slave
    CPS_CH_ADATA_FROM_MASTER = 2, // AT+ADATA=00, slave -> master
};

static StaticTask_t task_tcb;
static StackType_t task_stack[256];
static TaskHandle_t task;

static volatile bool link_up;
static volatile bool ptt_linked;
static volatile bool scanning;
static volatile bool ptt_down;
static volatile int ptt_battery = -1;
static SemaphoreHandle_t uart2_mutex;
static StaticSemaphore_t uart2_mutex_buffer;
static char line[BT_RX_LINE];
static uint16_t line_len;
static char module_version[32];
static char local_address[BT_MAC_SIZE];
static char remote_address[BT_MAC_SIZE];
static char ptt_address[BT_MAC_SIZE];
static char last_event[32];
static volatile uint8_t cps_channel;
static volatile bool cps_reply_expected;
static bt_device_t devices[BT_MAX_DEVICES];
static int device_count;

static bt_config_t config = {
    .magic = BT_CONFIG_MAGIC,
    .enabled = 1,
    .spk_gain = 25,
    .mic_gain = 15,
    .hf_mic_gain = 3,
    .spk_with_local = 1,
    .mic_bt_only = 1,
    .ptt_vox = 1,
    .audio_role = BT_ROLE_AG,
    .discoverable = 1,
    .name = "BFDM36",
    .dname = "BFDM36-AUDIO",
    .pin = "0000",
    .ptt_mac = "",
};
static uint8_t cps_data[CABLE_LINK_BUFFER_SIZE];
static uint16_t cps_data_len;
static uint32_t cps_data_remaining;
static bool cps_drop_frame;

static void apply_config(void);
static void write_cps_frame(uint8_t channel, const uint8_t *data, uint32_t length);

/* ---------------- Text entry (name / audio name / PIN / PTT MAC) ---------------- */

enum { FIELD_ALNUM = 0, FIELD_DIGITS = 1, FIELD_HEX = 2 };

static char field_edit[BT_DNAME_SIZE];
static uint8_t field_mode;
static uint8_t field_max;
static int8_t field_tap_key = -1;
static uint8_t field_tap_index;
static const char *field_title;
static void (*field_apply)(const char *value);
static const char *const name_taps[] = {
    "0", "1", "ABC2", "DEF3", "GHI4", "JKL5", "MNO6", "PQRS7", "TUV8", "WXYZ9",
};
static const char *const hex_taps[] = {
    "0", "1", "2A", "3B", "4C", "5D", "6E", "7F", "8", "9",
};

static bool is_alnum(char c)
{
    return ((c >= '0') && (c <= '9')) || ((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z'));
}

static void sanitize_name(char *name)
{
    char clean[BT_NAME_SIZE];
    size_t n = 0;

    for (size_t i = 0; (name[i] != '\0') && (n < (sizeof(clean) - 1)); i++) {
        if (is_alnum(name[i])) {
            clean[n++] = name[i];
        }
    }
    clean[n] = '\0';
    if (n == 0) {
        strcpy(clean, "BFDM36");
    }
    strcpy(name, clean);
}

static void sanitize_audio_name(char *name)
{
    char clean[BT_DNAME_SIZE];
    size_t n = 0;

    for (size_t i = 0; (name[i] != '\0') && (n < (sizeof(clean) - 1)); i++) {
        if (is_alnum(name[i])) {
            clean[n++] = name[i];
        }
    }
    clean[n] = '\0';
    if (n == 0) {
        strcpy(clean, "BFDM36-AUDIO");
    }
    strcpy(name, clean);
}

static void sanitize_pin(char *pin)
{
    char clean[BT_PIN_SIZE];
    size_t n = 0;

    for (size_t i = 0; (pin[i] != '\0') && (n < (sizeof(clean) - 1)); i++) {
        if ((pin[i] >= '0') && (pin[i] <= '9')) {
            clean[n++] = pin[i];
        }
    }
    clean[n] = '\0';
    if ((n < 4) || (n > 16)) {
        strcpy(clean, "0000");
    }
    strcpy(pin, clean);
}

static void sanitize_mac(char *mac)
{
    char clean[BT_MAC_SIZE];
    size_t n = 0;

    for (size_t i = 0; (mac[i] != '\0') && (n < (sizeof(clean) - 1)); i++) {
        char c = mac[i];

        if (((c >= '0') && (c <= '9')) || ((c >= 'A') && (c <= 'F')) || ((c >= 'a') && (c <= 'f'))) {
            clean[n++] = (char)((c >= 'a') ? (c - 'a' + 'A') : c);
        }
    }
    clean[n] = '\0';
    if (n != 12) {
        clean[0] = '\0';
    }
    strcpy(mac, clean);
}

static void field_enter(const char *value, uint8_t mode, uint8_t max, const char *title,
                        void (*apply)(const char *))
{
    snprintf(field_edit, sizeof(field_edit), "%s", value ? value : "");
    field_edit[sizeof(field_edit) - 1] = '\0';
    field_mode = mode;
    field_max = max;
    field_title = title;
    field_apply = apply;
    field_tap_key = -1;
    field_tap_index = 0;
}

static void field_commit(void)
{
    field_tap_key = -1;
    field_tap_index = 0;
}

static bool field_handle(const ui_event_t *ev)
{
    if (ev->type == UI_EVENT_TIMER) {
        if (field_tap_key >= 0) {
            field_commit();
            return true;
        }
        return false;
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) && (ev->key == UI_KEY_GREEN)) {
        field_commit();
        if (field_apply != NULL) {
            field_apply(field_edit);
        }
        ui_pop();
        return true;
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) && (ev->key == UI_KEY_HASH)) {
        size_t len = strlen(field_edit);

        if (len > 0) {
            field_edit[len - 1] = '\0';
        }
        field_commit();
        return true;
    }
    if (ev->type == UI_EVENT_KEY_PRESS) {
        int digit = ui_key_digit(ev->key);
        const char *const *taps = (field_mode == FIELD_HEX) ? hex_taps : name_taps;
        const char *chars;
        char selected;

        if ((digit < 0) || (digit > 9)) {
            return false;
        }
        chars = taps[digit];
        if (field_tap_key == digit) {
            field_tap_index++;
        } else {
            field_commit();
            field_tap_key = (int8_t)digit;
            field_tap_index = 0;
        }
        if (chars[field_tap_index] == '\0') {
            field_tap_index = 0;
        }
        selected = (field_mode == FIELD_DIGITS) ? chars[0] : chars[field_tap_index];
        size_t len = strlen(field_edit);

        if (len > 0) {
            field_edit[len - 1] = '\0';
        }
        if (strlen(field_edit) < field_max) {
            size_t pos = strlen(field_edit);

            field_edit[pos++] = selected;
            field_edit[pos] = '\0';
        }
        ui_timer_start(1000);
        return true;
    }
    list_handle_back(ev);
    return false;
}

static void field_draw(void)
{
    list_view_row_t row = {.icon = ICONS_COUNT, .selected = true};

    list_view_draw_title(field_title, NULL);
    row.name = text(BT_TEXT_PIN_CODE);
    row.value = field_edit;
    row.cursor = (int16_t)(strlen(field_edit) + 1);
    list_view_draw_row(0, &row);
    bottom_bar_draw_soft_keys(text(TEXT_UI_SAVE), text(TEXT_UI_BACK));
}

static void name_enter(void *arg)      { (void)arg; field_enter(config.name, FIELD_ALNUM, 15, text(BT_TEXT_NAME), bluetooth_set_name); }
static void audio_name_enter(void *arg){ (void)arg; field_enter(config.dname, FIELD_ALNUM, 20, text(BT_TEXT_AUDIO_NAME), bluetooth_set_audio_name); }
static void pin_enter(void *arg)       { (void)arg; field_enter(config.pin, FIELD_DIGITS, 16, text(BT_TEXT_PIN), bluetooth_set_pin); }
static void ptt_mac_enter(void *arg)   { (void)arg; field_enter(config.ptt_mac, FIELD_HEX, 12, text(BT_TEXT_PTT_BIND), bluetooth_set_ptt_mac); }

static const ui_screen_t ui_bt_name_screen       = {.enter = name_enter,       .handle = field_handle, .draw = field_draw};
static const ui_screen_t ui_bt_audio_name_screen = {.enter = audio_name_enter, .handle = field_handle, .draw = field_draw};
static const ui_screen_t ui_bt_pin_screen        = {.enter = pin_enter,        .handle = field_handle, .draw = field_draw};
static const ui_screen_t ui_bt_ptt_mac_screen    = {.enter = ptt_mac_enter,    .handle = field_handle, .draw = field_draw};

/* ---------------- Settings and module commands ---------------- */

static void config_load(void)
{
    bt_config_t saved;

    if (custom_data_read(BT_SETTINGS_TYPE, (uint8_t *)&saved, sizeof(saved)) && (saved.magic == BT_CONFIG_MAGIC)) {
        config = saved;
    }
    config.magic = BT_CONFIG_MAGIC;
    config.enabled = config.enabled ? 1 : 0;
    config.spk_gain = (config.spk_gain >= 15 && config.spk_gain <= 30) ? config.spk_gain : 25;
    config.mic_gain = (config.mic_gain >= 15 && config.mic_gain <= 30) ? config.mic_gain : 15;
    config.hf_mic_gain = (config.hf_mic_gain <= 14) ? config.hf_mic_gain : 3;
    config.spk_with_local = config.spk_with_local ? 1 : 0;
    config.mic_bt_only = config.mic_bt_only ? 1 : 0;
    config.ptt_vox = config.ptt_vox ? 1 : 0;
    config.audio_role = (config.audio_role == BT_ROLE_HF) ? BT_ROLE_HF : BT_ROLE_AG;
    config.discoverable = config.discoverable ? 1 : 0;
    config.name[sizeof(config.name) - 1] = '\0';
    sanitize_name(config.name);
    config.dname[sizeof(config.dname) - 1] = '\0';
    sanitize_audio_name(config.dname);
    config.pin[sizeof(config.pin) - 1] = '\0';
    sanitize_pin(config.pin);
    config.ptt_mac[sizeof(config.ptt_mac) - 1] = '\0';
    sanitize_mac(config.ptt_mac);
}

static void config_save(void)
{
    config.magic = BT_CONFIG_MAGIC;
    (void)custom_data_write(BT_SETTINGS_TYPE, (const uint8_t *)&config, sizeof(config));
}

static void send_raw(const char *s)
{
    uart2_write((const uint8_t *)s, (uint32_t)strlen(s));
}

static void send(const char *s)
{
    if (uart2_mutex == NULL) {
        send_raw(s);
        return;
    }
    xSemaphoreTake(uart2_mutex, portMAX_DELAY);
    send_raw(s);
    xSemaphoreGive(uart2_mutex);
}

static void sendf(const char *fmt, ...)
{
    char buffer[128];
    va_list args;
    int n;

    va_start(args, fmt);
    n = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if (n > 0) {
        send(buffer);
    }
}

static uint32_t parse_decimal(const char *s)
{
    uint32_t value = 0;

    while ((*s >= '0') && (*s <= '9')) {
        value = (value * 10) + (uint32_t)(*s - '0');
        s++;
    }
    return value;
}

static int parse_signed(const char *s, size_t length)
{
    bool negative = false;
    int value = 0;

    if ((length > 0) && (*s == '-')) {
        negative = true;
        s++;
        length--;
    }
    for (size_t i = 0; i < length; i++) {
        if ((s[i] < '0') || (s[i] > '9')) {
            break;
        }
        value = (value * 10) + (s[i] - '0');
    }
    return negative ? -value : value;
}

static int hex_value(char c)
{
    if ((c >= '0') && (c <= '9')) return c - '0';
    if ((c >= 'A') && (c <= 'F')) return c - 'A' + 10;
    if ((c >= 'a') && (c <= 'f')) return c - 'a' + 10;
    return -1;
}

static bool parse_address(const char *s, char address[BT_MAC_SIZE], const char **end)
{
    size_t length = strlen(s);

    for (size_t offset = 0; (offset + 12) <= length; offset++) {
        bool valid = true;

        for (int i = 0; i < 12; i++) {
            if (hex_value(s[offset + i]) < 0) {
                valid = false;
                break;
            }
        }
        if (valid) {
            for (int i = 0; i < 12; i++) {
                int v = hex_value(s[offset + i]);

                address[i] = (char)((v < 10) ? ('0' + v) : ('A' + v - 10));
            }
            address[12] = '\0';
            if (end != NULL) {
                *end = s + offset + 12;
            }
            return true;
        }
    }
    return false;
}

static void add_device(const char *address, const char *name, int8_t rssi)
{
    for (int i = 0; i < device_count; i++) {
        if (!strcmp(devices[i].address, address)) {
            if (name != NULL && name[0] != '\0') {
                snprintf(devices[i].name, sizeof(devices[i].name), "%s", name);
            }
            if (rssi != 0) {
                devices[i].rssi = rssi;
            }
            return;
        }
    }
    if (device_count < BT_MAX_DEVICES) {
        strcpy(devices[device_count].address, address);
        snprintf(devices[device_count].name, sizeof(devices[device_count].name), "%s", name ? name : "");
        devices[device_count].rssi = rssi;
        device_count++;
        ui_redraw();
    }
}

// Handles "+SCAN:<MAC>,<COD>,<RSSI>,<NAME>" and the older concatenated-MAC form.
static void parse_scan(const char *s)
{
    char address[BT_MAC_SIZE];
    const char *p = s;

    if (!parse_address(p, address, &p)) {
        return;
    }
    if (strcmp(address, "000000000000") == 0) {
        scanning = false; // the module reports end-of-scan with an all-zero address
        return;
    }
    if (*p == ',') {
        char name[BT_DNAME_SIZE] = "";
        int rssi = 0;
        const char *comma;

        p++;
        comma = strchr(p, ',');
        if (comma != NULL) {
            rssi = parse_signed(p, (size_t)(comma - p));
            p = comma + 1;
            snprintf(name, sizeof(name), "%s", p);
        }
        add_device(address, name, (int8_t)rssi);
        return;
    }
    add_device(address, "", 0);
    while (parse_address(p, address, &p)) {
        if (strcmp(address, "000000000000") != 0) {
            add_device(address, "", 0);
        }
    }
}

static void store_event(const char *prefix, const char *s)
{
    snprintf(last_event, sizeof(last_event), "%s%s", prefix, s);
    last_event[sizeof(last_event) - 1] = '\0';
}

static const char *skip_tag(const char *s, const char *tag)
{
    size_t n;

    if (*s == '+') {
        s++;
    }
    n = strlen(tag);
    if (strncmp(s, tag, n)) {
        return NULL;
    }
    s += n;
    if (*s == ':') {
        s++;
    }
    return s;
}

static void parse_connection(const char *s, bool connected)
{
    const char *p = skip_tag(s, connected ? "CONN" : "DISC");
    char address[BT_MAC_SIZE];
    bool is_ptt;
    bool is_host;

    if ((p == NULL) || !parse_address(p, address, &p)) {
        return;
    }
    is_ptt = (strstr(p, "PTTKEYDEVICE") != NULL);
    is_host = (strstr(p, "HOSTDEVICE") != NULL);

    if (is_ptt) {
        ptt_linked = connected;
        if (connected) {
            strcpy(ptt_address, address);
            snprintf(config.ptt_mac, sizeof(config.ptt_mac), "%s", address);
            config_save();
        } else {
            ptt_address[0] = '\0';
            ptt_down = false;
            ptt_battery = -1;
        }
        store_event(connected ? "PTT ON " : "PTT OFF", address);
    } else if (is_host) {
        if (connected) {
            strcpy(local_address, address);
        } else {
            local_address[0] = '\0';
        }
    } else {
        link_up = connected;
        if (connected) {
            strcpy(remote_address, address);
        } else {
            remote_address[0] = '\0';
        }
        bluetooth_audio(connected);
    }
    ui_redraw();
}

static void post_ptt_key(bool down)
{
    ui_event_t ev = {
        .type = down ? UI_EVENT_KEY_PRESS : UI_EVENT_KEY_RELEASE,
        .key = UI_KEY_PTT,
        .what = config.ptt_vox ? UI_KEY_FROM_VOX : 0,
    };

    ui_post(&ev);
}

static void module_init_commands(void)
{
    sendf("AT+AGHF=%u\r\n", (unsigned)config.audio_role);
    send("AT+VER?\r\n");
    send("AT+DNAME?\r\n");
    sendf("AT+HFMICGAIN=%u\r\n", (unsigned)config.hf_mic_gain);
    sendf("AT+HFDISCOVER=%u\r\n", (unsigned)config.discoverable);
    sendf("AT+SPKGAIN=%u\r\n", (unsigned)config.spk_gain);
    sendf("AT+MICGAIN=%u\r\n", (unsigned)config.mic_gain);
}

static void apply_config(void)
{
    if (!config.enabled) {
        bluetooth_audio(false);
        send("AT+AUTOCONN=0\r\n");
        return;
    }
    sendf("AT+LENAME=%s\r\n", config.name);
    sendf("AT+DNAME=%s\r\n", config.dname);
    sendf("AT+PIN=%s\r\n", config.pin);
    module_init_commands();
    send("AT+AUTOCONN=1\r\n");
    bluetooth_audio(link_up);
}

static uint32_t parse_line(const char *s)
{
    const char *p;

    if (!strncmp(s, "CONN", 4) || !strncmp(s, "+CONN", 5)) {
        parse_connection(s, true);
    } else if (!strncmp(s, "DISC", 4) || !strncmp(s, "+DISC", 5)) {
        parse_connection(s, false);
    } else if (!strncmp(s, "READY", 5)) {
        module_init_commands();
        apply_config();
        store_event("READY", "");
    } else if (!strncmp(s, "VER:", 4)) {
        strncpy(module_version, s + 4, sizeof(module_version) - 1);
        module_version[sizeof(module_version) - 1] = '\0';
    } else if (!strncmp(s, "DNAME:", 6) || !strncmp(s, "+DNAME:", 7)) {
        const char *value = skip_tag(s, "DNAME");

        if (value != NULL) {
            store_event("AUDIO NAME ", value);
        }
    } else if (!strncmp(s, "SCAN:", 5)) {
        parse_scan(s + 5);
    } else if (!strncmp(s, "+SCAN:", 6)) {
        parse_scan(s + 6);
    } else if (!strncmp(s, "HOSTDEVICE", 10)) {
        if (parse_address(s + 10, local_address, NULL)) {
            ui_redraw();
        }
    } else if (!strncmp(s, "LENAME:", 7)) {
        store_event("NAME ", s + 7);
    } else if (!strncmp(s, "PIN:", 4)) {
        store_event("PIN ", s + 4);
    } else if (!strncmp(s, "PTTKEY", 6) || !strncmp(s, "+PTTKEY", 7)) {
        p = skip_tag(s, "PTTKEY");
        if (p != NULL) {
            ptt_down = (parse_decimal(p) != 0);
            post_ptt_key(ptt_down);
            store_event("PTT ", p);
        }
    } else if (!strncmp(s, "PTTBATT", 7) || !strncmp(s, "+PTTBATT", 8)) {
        p = skip_tag(s, "PTTBATT");
        if (p != NULL) {
            ptt_battery = (int)parse_decimal(p);
            store_event("BATT ", p);
            ui_redraw();
        }
    } else if (!strncmp(s, "HFREQ", 5)) {
        store_event("HFREQ ", s + 5);
    } else if (!strncmp(s, "+DATA:00,", 9)) {
        cps_channel = CPS_CH_DATA;
        return parse_decimal(s + 9);
    } else if (!strncmp(s, "+ADATA:00,", 10)) {
        cps_channel = CPS_CH_ADATA_FROM_MASTER;
        return parse_decimal(s + 10);
    } else if (!strncmp(s, "+ADATA:01,", 10)) {
        cps_channel = CPS_CH_ADATA_TO_MASTER;
        return parse_decimal(s + 10);
    }
    return 0;
}

static void rx(uint8_t c)
{
    if (cps_data_remaining != 0) {
        if (!cps_drop_frame && (cps_data_len < sizeof(cps_data))) {
            cps_data[cps_data_len++] = c;
        }
        cps_data_remaining--;
        if (cps_data_remaining == 0) {
            if (!cps_drop_frame && (cps_data_len != 0)) {
                if ((cps_data_len >= 2) && (cps_data[0] == 'D') && (cps_data[1] == 'S')) {
                    static const uint8_t no_speed[] = {'D', 'S', 0};

                    write_cps_frame(cps_channel, no_speed, sizeof(no_speed));
                } else {
                    cps_reply_expected = true;
                    cable_link_inject(cps_data, cps_data_len);
                }
            }
            cps_data_len = 0;
            cps_drop_frame = false;
        }
        return;
    }

    if ((c == '\n') || (c == '\r')) {
        if (line_len != 0) {
            uint32_t remaining = parse_line(line);

            line[line_len] = '\0';
            line_len = 0;
            if (remaining != 0) {
                cps_data_len = 0;
                cps_data_remaining = remaining;
                cps_drop_frame = (remaining > sizeof(cps_data));
            }
        }
        return;
    }
    if (line_len < (sizeof(line) - 1)) {
        line[line_len++] = (char)c;
    } else {
        line_len = 0;
    }
}

static void bt_task(void *arg)
{
    (void)arg;

    for (;;) {
        uint8_t c;

        if (uart2_read(&c)) {
            rx(c);
        } else {
            vTaskDelay(2);
        }
    }
}

/* ---------------- Public API ---------------- */

void bluetooth_start(void)
{
    config_load();
    if (task) {
        return;
    }
    uart2_init(BT_UART_BAUD);
    uart2_mutex = xSemaphoreCreateMutexStatic(&uart2_mutex_buffer);
    task = xTaskCreateStatic(bt_task, "bluetooth", sizeof(task_stack) / sizeof(task_stack[0]), NULL,
                             tskIDLE_PRIORITY + 3, task_stack, &task_tcb);
}

bool bluetooth_enabled(void) { return config.enabled != 0; }

void bluetooth_set_enabled(bool on)
{
    config.enabled = on ? 1 : 0;
    config_save();
    if (!config.enabled) {
        bluetooth_scan_stop();
        if (remote_address[0]) {
            sendf("AT+DISC=%s\r\n", remote_address);
        }
    }
    apply_config();
    ui_redraw();
}

bool bluetooth_connected(void) { return link_up && config.enabled; }
bool bluetooth_ptt_linked(void) { return ptt_linked && config.enabled; }
bool bluetooth_scanning(void) { return scanning && config.enabled; }

const char *bluetooth_name(void) { return config.name; }
const char *bluetooth_audio_name(void) { return config.dname; }
const char *bluetooth_pin(void) { return config.pin; }
const char *bluetooth_address(void) { return local_address; }
const char *bluetooth_version(void) { return module_version; }
const char *bluetooth_ptt_mac(void) { return config.ptt_mac; }

void bluetooth_set_name(const char *name)
{
    snprintf(config.name, sizeof(config.name), "%s", name ? name : "");
    config.name[sizeof(config.name) - 1] = '\0';
    sanitize_name(config.name);
    config_save();
    sendf("AT+LENAME=%s\r\n", config.name);
    ui_redraw();
}

void bluetooth_set_audio_name(const char *name)
{
    snprintf(config.dname, sizeof(config.dname), "%s", name ? name : "");
    config.dname[sizeof(config.dname) - 1] = '\0';
    sanitize_audio_name(config.dname);
    config_save();
    sendf("AT+DNAME=%s\r\n", config.dname);
    ui_redraw();
}

void bluetooth_set_pin(const char *pin)
{
    snprintf(config.pin, sizeof(config.pin), "%s", pin ? pin : "");
    config.pin[sizeof(config.pin) - 1] = '\0';
    sanitize_pin(config.pin);
    config_save();
    sendf("AT+PIN=%s\r\n", config.pin);
    ui_redraw();
}

uint8_t bluetooth_spk_gain(void) { return config.spk_gain; }
uint8_t bluetooth_mic_gain(void) { return config.mic_gain; }
uint8_t bluetooth_hf_mic_gain(void) { return config.hf_mic_gain; }
uint8_t bluetooth_audio_role(void) { return config.audio_role; }
bool bluetooth_spk_with_local(void) { return config.spk_with_local != 0; }
bool bluetooth_mic_from_bt_only(void) { return config.mic_bt_only != 0; }
bool bluetooth_discoverable(void) { return config.discoverable != 0; }

void bluetooth_set_spk_gain(uint8_t gain)
{
    if ((gain < 15) || (gain > 30) || (gain == config.spk_gain)) return;
    config.spk_gain = gain;
    config_save();
    sendf("AT+SPKGAIN=%u\r\n", (unsigned)gain);
}

void bluetooth_set_mic_gain(uint8_t gain)
{
    if ((gain < 15) || (gain > 30) || (gain == config.mic_gain)) return;
    config.mic_gain = gain;
    config_save();
    sendf("AT+MICGAIN=%u\r\n", (unsigned)gain);
}

void bluetooth_set_hf_mic_gain(uint8_t gain)
{
    if ((gain > 14) || (gain == config.hf_mic_gain)) return;
    config.hf_mic_gain = gain;
    config_save();
    sendf("AT+HFMICGAIN=%u\r\n", (unsigned)gain);
}

void bluetooth_set_audio_role(uint8_t role)
{
    uint8_t next = (role == BT_ROLE_HF) ? BT_ROLE_HF : BT_ROLE_AG;

    if (next == config.audio_role) return;
    config.audio_role = next;
    config_save();
    sendf("AT+AGHF=%u\r\n", (unsigned)next);
    bluetooth_audio(link_up);
    ui_redraw();
}

void bluetooth_set_spk_with_local(bool on)
{
    config.spk_with_local = on ? 1 : 0;
    config_save();
    bluetooth_audio(link_up);
}

void bluetooth_set_mic_from_bt_only(bool on)
{
    config.mic_bt_only = on ? 1 : 0;
    config_save();
    bluetooth_audio(link_up);
}

void bluetooth_set_discoverable(bool on)
{
    config.discoverable = on ? 1 : 0;
    config_save();
    sendf("AT+HFDISCOVER=%u\r\n", (unsigned)config.discoverable);
    ui_redraw();
}

void bluetooth_audio(bool on)
{
    bool enable = on && config.enabled;
    bool ag = (config.audio_role == BT_ROLE_AG);
    bool spk = enable && ag && config.spk_with_local;
    bool mic = enable && ag && config.mic_bt_only;
    bool audio = enable && ag && (spk || mic);
    char role_cmd[24];

    snprintf(role_cmd, sizeof(role_cmd), "AT+AGHF=%u\r\n", (unsigned)config.audio_role);
    if (uart2_mutex == NULL) {
        send_raw(role_cmd);
        send_raw(spk ? "AT+SPKEN=1\r\n" : "AT+SPKEN=0\r\n");
        send_raw(mic ? "AT+MICEN=1\r\n" : "AT+MICEN=0\r\n");
        send_raw(audio ? "AT+AUDIO=1\r\n" : "AT+AUDIO=0\r\n");
        return;
    }
    xSemaphoreTake(uart2_mutex, portMAX_DELAY);
    send_raw(role_cmd);
    send_raw(spk ? "AT+SPKEN=1\r\n" : "AT+SPKEN=0\r\n");
    send_raw(mic ? "AT+MICEN=1\r\n" : "AT+MICEN=0\r\n");
    send_raw(audio ? "AT+AUDIO=1\r\n" : "AT+AUDIO=0\r\n");
    xSemaphoreGive(uart2_mutex);
}

void bluetooth_scan_start(void)
{
    if (!config.enabled) return;
    device_count = 0;
    scanning = true;
    send("AT+SCAN=1\r\n");
    ui_redraw();
}

void bluetooth_scan_stop(void)
{
    if (!config.enabled) return;
    scanning = false;
    send("AT+SCAN=0\r\n");
    ui_redraw();
}

void bluetooth_auto_connect(void)
{
    if (config.enabled) {
        send("AT+SCAN=2\r\n");
    }
}

int bluetooth_device_count(void) { return device_count; }

void bluetooth_device_name(int index, char *buffer, size_t size)
{
    if ((index < 0) || (index >= device_count) || (size == 0)) {
        if (size != 0) buffer[0] = '\0';
        return;
    }
    snprintf(buffer, size, "%s", devices[index].name[0] ? devices[index].name : devices[index].address);
}

void bluetooth_device_value(int index, char *buffer, size_t size)
{
    if ((index < 0) || (index >= device_count) || (size == 0)) {
        if (size != 0) buffer[0] = '\0';
        return;
    }
    if (devices[index].rssi == 0) {
        buffer[0] = '\0';
    } else {
        snprintf(buffer, size, "%ddBm", (int)devices[index].rssi);
    }
}

void bluetooth_device_connect(int index)
{
    if ((index < 0) || (index >= device_count) || !config.enabled) return;
    bluetooth_scan_stop();
    sendf("AT+CONN=%s\r\n", devices[index].address);
}

void bluetooth_disconnect(void)
{
    if (!config.enabled) return;
    if (remote_address[0]) sendf("AT+DISC=%s\r\n", remote_address);
    else send("AT+DISC=000000000000\r\n");
}

int bluetooth_ptt_battery(void) { return ptt_battery; }

void bluetooth_ptt_battery_query(void)
{
    if (config.enabled) send("AT+PTTBATT?\r\n");
}

void bluetooth_ptt_scan_start(void)
{
    if (config.enabled) send("AT+LESCAN=2\r\n");
}

void bluetooth_set_ptt_mac(const char *mac)
{
    char clean[BT_MAC_SIZE];

    snprintf(clean, sizeof(clean), "%s", mac ? mac : "");
    clean[sizeof(clean) - 1] = '\0';
    sanitize_mac(clean);
    if (clean[0] == '\0') {
        clean[0] = '\0';
    } else {
        snprintf(config.ptt_mac, sizeof(config.ptt_mac), "%s", clean);
        config_save();
        sendf("AT+LESCAN=%s\r\n", config.ptt_mac);
    }
    ui_redraw();
}

void bluetooth_ptt_disconnect(void)
{
    if (config.enabled) send("AT+LEDISC=000000000000\r\n");
}

bool bluetooth_ptt_vox(void) { return config.ptt_vox != 0; }

void bluetooth_ptt_set_vox(bool on)
{
    config.ptt_vox = on ? 1 : 0;
    config_save();
    ui_redraw();
}

bool bluetooth_ptt_down(void) { return ptt_down; }

void bluetooth_hf_command(const char *command)
{
    if (!config.enabled || (command == NULL)) return;
    if (config.audio_role != BT_ROLE_HF) return;
    sendf("AT+%s\r\n", command);
}

static void write_cps_frame(uint8_t channel, const uint8_t *data, uint32_t length)
{
    char header[32];
    int n;
    const char *fmt;

    if (!config.enabled || (data == NULL) || (length == 0)) return;
    fmt = (channel == CPS_CH_ADATA_TO_MASTER) ? "AT+ADATA=01,%u\r\n"
        : (channel == CPS_CH_ADATA_FROM_MASTER) ? "AT+ADATA=00,%u\r\n"
        : "AT+DATA=00,%u\r\n";
    n = snprintf(header, sizeof(header), fmt, (unsigned)length);
    if (n <= 0) return;

    if (uart2_mutex == NULL) {
        send_raw(header);
        uart2_write(data, length);
        return;
    }
    xSemaphoreTake(uart2_mutex, portMAX_DELAY);
    send_raw(header);
    uart2_write(data, length);
    xSemaphoreGive(uart2_mutex);
}

void bluetooth_write_data(const uint8_t *data, uint32_t length)
{
    write_cps_frame(CPS_CH_DATA, data, length);
}

void bluetooth_cps_reply(const uint8_t *data, uint32_t length)
{
    if (!cps_reply_expected) return;
    cps_reply_expected = false;
    if (!config.enabled) return;
    write_cps_frame(cps_channel, data, length);
}

void bluetooth_adata_send(bool from_slave, const uint8_t *data, uint32_t length)
{
    write_cps_frame(from_slave ? CPS_CH_ADATA_FROM_MASTER : CPS_CH_ADATA_TO_MASTER, data, length);
}

void bluetooth_module_command(const char *command)
{
    if (!config.enabled || (command == NULL)) return;
    sendf("%s\r\n", command);
}

const char *bluetooth_last_event(void) { return last_event; }

/* ---------------- Menu ---------------- */

const char *bluetooth_menu_text(text_id_t id)
{
    switch ((int)id) {
    case (int)BT_TEXT_MENU:           return "蓝牙互联";
    case (int)BT_TEXT_SWITCH:         return "蓝牙开关";
    case (int)BT_TEXT_MODE:           return "音频角色";
    case (int)BT_TEXT_NAME:           return "蓝牙广播名";
    case (int)BT_TEXT_ADDRESS:        return "蓝牙地址";
    case (int)BT_TEXT_DEVICES:        return "耳机设备";
    case (int)BT_TEXT_INFO:           return "蓝牙信息";
    case (int)BT_TEXT_ACTIVE:         return "AG 主";
    case (int)BT_TEXT_PASSIVE:        return "HF 从";
    case (int)BT_TEXT_VERSION:        return "模块版本";
    case (int)BT_TEXT_LINK:           return "链路";
    case (int)BT_TEXT_LOCAL_NAME:     return "名称";
    case (int)BT_TEXT_LOCAL_ADDR:     return "地址";
    case (int)BT_TEXT_LAST_EVENT:     return "事件";
    case (int)BT_TEXT_CONNECTED:      return "已连接";
    case (int)BT_TEXT_IDLE:           return "未连接";
    case (int)BT_TEXT_NO_DEVICES:     return "无设备";
    case (int)BT_TEXT_SAVING:         return "已保存";
    case (int)BT_TEXT_PAIR:           return "搜索耳机";
    case (int)BT_TEXT_PIN:            return "配对码";
    case (int)BT_TEXT_AUDIO:          return "音频设置";
    case (int)BT_TEXT_PTT:            return "无线 PTT";
    case (int)BT_TEXT_SPK_GAIN:       return "耳机音量";
    case (int)BT_TEXT_MIC_GAIN:       return "麦克风增益";
    case (int)BT_TEXT_SPK_BOTH:       return "蓝牙+本机喇叭";
    case (int)BT_TEXT_MIC_BT_ONLY:    return "蓝牙或本机麦";
    case (int)BT_TEXT_PTT_VOX:        return "PTT 无锁";
    case (int)BT_TEXT_PTT_SCAN:       return "PTT 配对";
    case (int)BT_TEXT_PTT_CONNECT:    return "连接 PTT";
    case (int)BT_TEXT_PTT_DISCONNECT: return "断开 PTT";
    case (int)BT_TEXT_PTT_BATTERY:    return "PTT 电量";
    case (int)BT_TEXT_DISCONNECT:     return "断开耳机";
    case (int)BT_TEXT_SEARCHING:      return "搜索中";
    case (int)BT_TEXT_HEADSET_LINK:   return "耳机链路";
    case (int)BT_TEXT_PTT_LINK:       return "PTT 链路";
    case (int)BT_TEXT_PIN_CODE:       return "配对码";
    case (int)BT_TEXT_AUTO_CONNECT:   return "自动连接耳机";
    case (int)BT_TEXT_AUDIO_NAME:     return "蓝牙音频名";
    case (int)BT_TEXT_ANALOG_GAIN:    return "模拟增益";
    case (int)BT_TEXT_ROLE:           return "音频角色";
    case (int)BT_TEXT_DISCOVERABLE:   return "配对可见";
    case (int)BT_TEXT_REFRESH:        return "刷新电量";
    case (int)BT_TEXT_PTT_BIND:       return "PTT MAC 绑定";
    case (int)BT_TEXT_PHONE:          return "电话控制";
    case (int)BT_TEXT_ANSWER:         return "接听";
    case (int)BT_TEXT_HANGUP:         return "挂断";
    case (int)BT_TEXT_REDIAL:         return "末号重拨";
    case (int)BT_TEXT_VOICE_ASSIST:   return "语音助手";
    case (int)BT_TEXT_PLAY:           return "播放";
    case (int)BT_TEXT_PAUSE:          return "暂停";
    case (int)BT_TEXT_STOP:           return "停止";
    case (int)BT_TEXT_PREV:           return "上一曲";
    case (int)BT_TEXT_NEXT:           return "下一曲";
    case (int)BT_TEXT_MAINTENANCE:    return "模块维护";
    case (int)BT_TEXT_RESTART:        return "重启模块";
    case (int)BT_TEXT_FACTORY_RESET:  return "恢复出厂";
    default: return "?";
    }
}

static void on_off_format(bool on, char *buffer, size_t size)
{
    snprintf(buffer, size, "%s", text(on ? TEXT_ON : TEXT_OFF));
}

static void bt_enabled_format(char *buffer, size_t size) { on_off_format(config.enabled, buffer, size); }
static void bt_enabled_change(int d, uint8_t m) { (void)d; (void)m; bluetooth_set_enabled(!config.enabled); }
static const ui_custom_t bt_enabled = {.format = bt_enabled_format, .change = bt_enabled_change};

static void bt_scan_format(char *buffer, size_t size)
{
    snprintf(buffer, size, "%s", bluetooth_scanning() ? text(BT_TEXT_SEARCHING) : text(BT_TEXT_IDLE));
}
static void bt_scan_select(void)
{
    if (bluetooth_scanning()) bluetooth_scan_stop();
    else bluetooth_scan_start();
}
static const ui_custom_t bt_scan = {.format = bt_scan_format, .select = bt_scan_select};

static void bt_auto_format(char *buffer, size_t size)
{
    snprintf(buffer, size, "%s", link_up ? text(BT_TEXT_CONNECTED) : text(BT_TEXT_IDLE));
}
static void bt_auto_select(void) { bluetooth_auto_connect(); }
static const ui_custom_t bt_auto = {.format = bt_auto_format, .select = bt_auto_select};

static void bt_disconnect_format(char *buffer, size_t size)
{
    snprintf(buffer, size, "%s", bluetooth_connected() ? text(BT_TEXT_CONNECTED) : text(BT_TEXT_IDLE));
}
static void bt_disconnect_select(void) { bluetooth_disconnect(); }
static const ui_custom_t bt_disconnect = {.format = bt_disconnect_format, .select = bt_disconnect_select};

static void gain_format(uint8_t value, char *buffer, size_t size)
{
    snprintf(buffer, size, "%u", (unsigned)value);
}
static void spk_gain_format(char *b, size_t n) { gain_format(config.spk_gain, b, n); }
static void spk_gain_change(int d, uint8_t m)
{
    int v = (int)config.spk_gain + d;
    (void)m;
    bluetooth_set_spk_gain((uint8_t)((v < 15) ? 15 : (v > 30) ? 30 : v));
}
static const ui_custom_t spk_gain = {.format = spk_gain_format, .change = spk_gain_change};

static void mic_gain_format(char *b, size_t n) { gain_format(config.mic_gain, b, n); }
static void mic_gain_change(int d, uint8_t m)
{
    int v = (int)config.mic_gain + d;
    (void)m;
    bluetooth_set_mic_gain((uint8_t)((v < 15) ? 15 : (v > 30) ? 30 : v));
}
static const ui_custom_t mic_gain = {.format = mic_gain_format, .change = mic_gain_change};

static void hf_gain_format(char *b, size_t n) { gain_format(config.hf_mic_gain, b, n); }
static void hf_gain_change(int d, uint8_t m)
{
    int v = (int)config.hf_mic_gain + d;
    (void)m;
    bluetooth_set_hf_mic_gain((uint8_t)((v < 0) ? 0 : (v > 14) ? 14 : v));
}
static const ui_custom_t hf_gain = {.format = hf_gain_format, .change = hf_gain_change};

static void role_format(char *b, size_t n)
{
    snprintf(b, n, "%s", text((config.audio_role == BT_ROLE_HF) ? BT_TEXT_PASSIVE : BT_TEXT_ACTIVE));
}
static void role_change(int d, uint8_t m)
{
    (void)d; (void)m;
    bluetooth_set_audio_role((config.audio_role == BT_ROLE_HF) ? BT_ROLE_AG : BT_ROLE_HF);
}
static const ui_custom_t role = {.format = role_format, .change = role_change};

static void spk_both_format(char *b, size_t n) { on_off_format(config.spk_with_local, b, n); }
static void spk_both_change(int d, uint8_t m) { (void)d; (void)m; bluetooth_set_spk_with_local(!config.spk_with_local); }
static const ui_custom_t spk_both = {.format = spk_both_format, .change = spk_both_change};

static void mic_bt_format(char *b, size_t n) { on_off_format(config.mic_bt_only, b, n); }
static void mic_bt_change(int d, uint8_t m) { (void)d; (void)m; bluetooth_set_mic_from_bt_only(!config.mic_bt_only); }
static const ui_custom_t mic_bt = {.format = mic_bt_format, .change = mic_bt_change};

static void discover_format(char *b, size_t n) { on_off_format(config.discoverable, b, n); }
static void discover_change(int d, uint8_t m) { (void)d; (void)m; bluetooth_set_discoverable(!config.discoverable); }
static const ui_custom_t discover = {.format = discover_format, .change = discover_change};

static const ui_item_t bt_audio_items[] = {
    {BT_TEXT_SPK_GAIN,    ICONS_COUNT, UI_ITEM_CUSTOM, &spk_gain, NULL},
    {BT_TEXT_MIC_GAIN,    ICONS_COUNT, UI_ITEM_CUSTOM, &mic_gain, NULL},
    {BT_TEXT_ANALOG_GAIN, ICONS_COUNT, UI_ITEM_CUSTOM, &hf_gain, NULL},
    {BT_TEXT_MODE,        ICONS_COUNT, UI_ITEM_CUSTOM, &role, NULL},
    {BT_TEXT_SPK_BOTH,    ICONS_COUNT, UI_ITEM_CUSTOM, &spk_both, NULL},
    {BT_TEXT_MIC_BT_ONLY, ICONS_COUNT, UI_ITEM_CUSTOM, &mic_bt, NULL},
    {BT_TEXT_DISCOVERABLE, ICONS_COUNT, UI_ITEM_CUSTOM, &discover, NULL},
};
static const ui_list_t bt_audio_list = {
    .title = BT_TEXT_AUDIO,
    .items = bt_audio_items,
    .count = sizeof(bt_audio_items) / sizeof(bt_audio_items[0]),
};

static void ptt_vox_format(char *b, size_t n) { on_off_format(config.ptt_vox, b, n); }
static void ptt_vox_change(int d, uint8_t m) { (void)d; (void)m; bluetooth_ptt_set_vox(!config.ptt_vox); }
static const ui_custom_t ptt_vox = {.format = ptt_vox_format, .change = ptt_vox_change};

static void ptt_scan_format(char *b, size_t n)
{
    snprintf(b, n, "%s", bluetooth_ptt_linked() ? text(BT_TEXT_CONNECTED) : text(BT_TEXT_IDLE));
}
static void ptt_scan_select(void) { bluetooth_ptt_scan_start(); }
static const ui_custom_t ptt_scan = {.format = ptt_scan_format, .select = ptt_scan_select};

static void ptt_disconnect_format(char *b, size_t n)
{
    snprintf(b, n, "%s", bluetooth_ptt_linked() ? ptt_address : text(BT_TEXT_IDLE));
}
static void ptt_disconnect_select(void) { bluetooth_ptt_disconnect(); }
static const ui_custom_t ptt_disconnect = {.format = ptt_disconnect_format, .select = ptt_disconnect_select};

static void ptt_battery_format(char *b, size_t n)
{
    if (ptt_battery < 0) snprintf(b, n, "%s", text(BT_TEXT_NO_DEVICES));
    else snprintf(b, n, "%d%%", ptt_battery);
}
static const ui_custom_t ptt_battery_item = {.format = ptt_battery_format};

static void ptt_refresh_format(char *b, size_t n) { snprintf(b, n, "%s", config.ptt_mac); }
static void ptt_refresh_select(void) { bluetooth_ptt_battery_query(); }
static const ui_custom_t ptt_refresh = {.format = ptt_refresh_format, .select = ptt_refresh_select};

static const ui_item_t bt_ptt_items[] = {
    {BT_TEXT_PTT_SCAN,       ICONS_COUNT, UI_ITEM_CUSTOM, &ptt_scan, NULL},
    {BT_TEXT_PTT_BIND,       ICONS_COUNT, UI_ITEM_SCREEN, &ui_bt_ptt_mac_screen, NULL},
    {BT_TEXT_PTT_DISCONNECT, ICONS_COUNT, UI_ITEM_CUSTOM, &ptt_disconnect, NULL},
    {BT_TEXT_PTT_BATTERY,    ICONS_COUNT, UI_ITEM_CUSTOM, &ptt_battery_item, NULL},
    {BT_TEXT_REFRESH,        ICONS_COUNT, UI_ITEM_CUSTOM, &ptt_refresh, NULL},
    {BT_TEXT_PTT_VOX,        ICONS_COUNT, UI_ITEM_CUSTOM, &ptt_vox, NULL},
};
static const ui_list_t bt_ptt_list = {
    .title = BT_TEXT_PTT,
    .items = bt_ptt_items,
    .count = sizeof(bt_ptt_items) / sizeof(bt_ptt_items[0]),
};

/* HF slave-mode phone controls (only effective at AT+AGHF=1). */
static const char *const hf_commands[] = {
    "HFANSWER=1", "HFHANGUP=1", "LASTNO=1", "HFBVRA=1", "HFPALY=1",
    "HFPAUSE=1", "HFSTOP=1", "HFPREV=1", "HFNEXT=1",
};
static void hf_item_format_dummy(char *b, size_t n) { (void)b; (void)n; }
static void hf_item_select(void)
{
    int32_t index = *ui_state();

    if ((index >= 0) && ((size_t)index < (sizeof(hf_commands) / sizeof(hf_commands[0])))) {
        bluetooth_hf_command(hf_commands[index]);
    }
}
static const ui_custom_t hf_item = {.format = hf_item_format_dummy, .select = hf_item_select};

#define HF_ITEM(label) {label, ICONS_COUNT, UI_ITEM_CUSTOM, &hf_item, NULL}
static const ui_item_t bt_phone_items[] = {
    HF_ITEM(BT_TEXT_ANSWER), HF_ITEM(BT_TEXT_HANGUP), HF_ITEM(BT_TEXT_REDIAL),
    HF_ITEM(BT_TEXT_VOICE_ASSIST), HF_ITEM(BT_TEXT_PLAY), HF_ITEM(BT_TEXT_PAUSE),
    HF_ITEM(BT_TEXT_STOP), HF_ITEM(BT_TEXT_PREV), HF_ITEM(BT_TEXT_NEXT),
};
#undef HF_ITEM
static const ui_list_t bt_phone_list = {
    .title = BT_TEXT_PHONE,
    .items = bt_phone_items,
    .count = sizeof(bt_phone_items) / sizeof(bt_phone_items[0]),
};

static void restart_select(void) { bluetooth_module_command("AT+Z=1"); }
static void factory_select(void) { bluetooth_module_command("AT+Z=2"); }
static void restart_format(char *b, size_t n) { snprintf(b, n, "%s", text(BT_TEXT_RESTART)); }
static void factory_format(char *b, size_t n) { snprintf(b, n, "%s", text(BT_TEXT_FACTORY_RESET)); }
static const ui_custom_t restart_item = {.format = restart_format, .select = restart_select};
static const ui_custom_t factory_item = {.format = factory_format, .select = factory_select};

static const ui_item_t bt_maintenance_items[] = {
    {BT_TEXT_RESTART,       ICONS_COUNT, UI_ITEM_CUSTOM, &restart_item, NULL},
    {BT_TEXT_FACTORY_RESET, ICONS_COUNT, UI_ITEM_CUSTOM, &factory_item, NULL},
};
static const ui_list_t bt_maintenance_list = {
    .title = BT_TEXT_MAINTENANCE,
    .items = bt_maintenance_items,
    .count = sizeof(bt_maintenance_items) / sizeof(bt_maintenance_items[0]),
};

/* ---------------- Device list and info ---------------- */

static const ui_pick_list_t bluetooth_devices = {
    .title = BT_TEXT_DEVICES,
    .icon = ICONS_COUNT,
    .count = bluetooth_device_count,
    .name = bluetooth_device_name,
    .value = bluetooth_device_value,
    .pick = bluetooth_device_connect,
};

static bool info_handle(const ui_event_t *ev)
{
    list_handle_back(ev);
    return false;
}

static void info_draw(void)
{
    list_view_row_t row = {.icon = ICONS_COUNT};
    char value[24];
    int line = 0;

    list_view_draw_title(text(BT_TEXT_INFO), NULL);

#define INFO_ROW(label, text_value) do { \
        row.name = text(label); \
        snprintf(value, sizeof(value), "%.23s", (text_value)); \
        row.value = value; \
        list_view_draw_row(line++, &row); \
    } while (0)

    INFO_ROW(BT_TEXT_VERSION, module_version[0] ? module_version : text(TEXT_NONE));
    INFO_ROW(BT_TEXT_NAME, config.name);
    INFO_ROW(BT_TEXT_AUDIO_NAME, config.dname);
    INFO_ROW(BT_TEXT_ROLE, text((config.audio_role == BT_ROLE_HF) ? BT_TEXT_PASSIVE : BT_TEXT_ACTIVE));
    INFO_ROW(BT_TEXT_LOCAL_ADDR, local_address[0] ? local_address : text(TEXT_NONE));
    INFO_ROW(BT_TEXT_HEADSET_LINK, bluetooth_connected() ? text(BT_TEXT_CONNECTED) : text(BT_TEXT_IDLE));
    INFO_ROW(BT_TEXT_PTT_LINK, bluetooth_ptt_linked() ? text(BT_TEXT_CONNECTED) : text(BT_TEXT_IDLE));
    INFO_ROW(BT_TEXT_PTT_BIND, config.ptt_mac[0] ? config.ptt_mac : text(TEXT_NONE));
    if (ptt_battery < 0) {
        INFO_ROW(BT_TEXT_PTT_BATTERY, text(TEXT_NONE));
    } else {
        char battery[12];

        snprintf(battery, sizeof(battery), "%d%%", ptt_battery);
        INFO_ROW(BT_TEXT_PTT_BATTERY, battery);
    }
    INFO_ROW(BT_TEXT_LAST_EVENT, last_event[0] ? last_event : text(TEXT_NONE));
#undef INFO_ROW

    bottom_bar_draw_soft_keys(NULL, text(TEXT_UI_BACK));
}

static const ui_screen_t ui_bt_info_screen = {.handle = info_handle, .draw = info_draw};

static const ui_item_t bluetooth_items[] = {
    {BT_TEXT_SWITCH,      ICONS_BLUETOOTH, UI_ITEM_CUSTOM, &bt_enabled, NULL},
    {BT_TEXT_PAIR,        ICONS_BLUETOOTH, UI_ITEM_CUSTOM, &bt_scan, NULL},
    {BT_TEXT_AUTO_CONNECT, ICONS_BLUETOOTH, UI_ITEM_CUSTOM, &bt_auto, NULL},
    {BT_TEXT_NAME,        ICONS_BLUETOOTH, UI_ITEM_SCREEN, &ui_bt_name_screen, NULL},
    {BT_TEXT_AUDIO_NAME,  ICONS_BLUETOOTH, UI_ITEM_SCREEN, &ui_bt_audio_name_screen, NULL},
    {BT_TEXT_PIN,         ICONS_BLUETOOTH, UI_ITEM_SCREEN, &ui_bt_pin_screen, NULL},
    {BT_TEXT_DEVICES,     ICONS_BLUETOOTH, UI_ITEM_SCREEN, &pick_list_screen, (void *)&bluetooth_devices},
    {BT_TEXT_DISCONNECT,  ICONS_BLUETOOTH, UI_ITEM_CUSTOM, &bt_disconnect, NULL},
    {BT_TEXT_AUDIO,       ICONS_BLUETOOTH, UI_ITEM_LIST, &bt_audio_list, NULL},
    {BT_TEXT_PTT,         ICONS_BLUETOOTH, UI_ITEM_LIST, &bt_ptt_list, NULL},
    {BT_TEXT_PHONE,       ICONS_BLUETOOTH, UI_ITEM_LIST, &bt_phone_list, NULL},
    {BT_TEXT_MAINTENANCE, ICONS_BLUETOOTH, UI_ITEM_LIST, &bt_maintenance_list, NULL},
    {BT_TEXT_INFO,        ICONS_BLUETOOTH, UI_ITEM_SCREEN, &ui_bt_info_screen, NULL},
};

const ui_list_t bluetooth_menu = {
    .title = BT_TEXT_MENU,
    .items = bluetooth_items,
    .count = sizeof(bluetooth_items) / sizeof(bluetooth_items[0]),
};

#endif // BOARD_DM36
