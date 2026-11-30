/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 * DM36 adaptation by BG2LNY
 *
 * OpenDMR, service: the DM-36 LytLink Bluetooth module (UART2, 115200 8N1).
 * The stock DM36.NRFB.01.026 drives a separate ET25SE Bluetooth PTT/audio module over AT commands.
 * Only the DM-36 build includes this service; DM-32 has no Bluetooth hardware.
 */

#ifndef DM32_BLUETOOTH_H
#define DM32_BLUETOOTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Audio roles: AG is the gateway to a headset, HF is the hands-free slave of a phone. */
#define BT_ROLE_AG 0
#define BT_ROLE_HF 1

/* Lifecycle and link state */

void bluetooth_start(void);
bool bluetooth_enabled(void);
void bluetooth_set_enabled(bool on);
bool bluetooth_connected(void);    // BT2.0 headset / SCO link up
bool bluetooth_ptt_linked(void);   // BLE PTT key device linked
bool bluetooth_scanning(void);     // AT+SCAN=1 in progress

/* Identity */

const char *bluetooth_name(void);
void bluetooth_set_name(const char *name);      // BLE broadcast name, alphanumeric, up to 15
const char *bluetooth_audio_name(void);
void bluetooth_set_audio_name(const char *name); // BT2.0 (HFP) name, alphanumeric, up to 20
const char *bluetooth_pin(void);
void bluetooth_set_pin(const char *pin);         // 4..16 digits
const char *bluetooth_address(void);
const char *bluetooth_version(void);

/* Audio settings (module-side channels; the analog routing is wired on the PCB) */

uint8_t bluetooth_spk_gain(void); // LINE_IN / speaker digital gain, 15..30
void bluetooth_set_spk_gain(uint8_t gain);
uint8_t bluetooth_mic_gain(void); // DAC_OUT / microphone digital gain, 15..30
void bluetooth_set_mic_gain(uint8_t gain);
uint8_t bluetooth_hf_mic_gain(void); // LINE_IN / MIC analog gain, 0..14
void bluetooth_set_hf_mic_gain(uint8_t gain);
uint8_t bluetooth_audio_role(void);
void bluetooth_set_audio_role(uint8_t role);
bool bluetooth_spk_with_local(void); // AT+SPKEN
void bluetooth_set_spk_with_local(bool on);
bool bluetooth_mic_from_bt_only(void); // AT+MICEN
void bluetooth_set_mic_from_bt_only(bool on);
bool bluetooth_discoverable(void);   // AT+HFDISCOVER
void bluetooth_set_discoverable(bool on);
void bluetooth_audio(bool on);       // AT+AUDIO / AT+SPKEN / AT+MICEN

/* Headset discovery */

void bluetooth_scan_start(void);  // AT+SCAN=1
void bluetooth_scan_stop(void);   // AT+SCAN=0
void bluetooth_auto_connect(void); // AT+SCAN=2
int bluetooth_device_count(void);
void bluetooth_device_name(int index, char *buffer, size_t size);
void bluetooth_device_value(int index, char *buffer, size_t size); // RSSI on the right
void bluetooth_device_connect(int index);
void bluetooth_disconnect(void);

/* Wireless PTT */

int bluetooth_ptt_battery(void); // last +PTTBATT value, -1 when unknown
void bluetooth_ptt_battery_query(void); // AT+PTTBATT?
void bluetooth_ptt_scan_start(void);    // AT+LESCAN=2
const char *bluetooth_ptt_mac(void);
void bluetooth_set_ptt_mac(const char *mac); // AT+LESCAN=<macaddr>, 12 hex digits
void bluetooth_ptt_disconnect(void);
bool bluetooth_ptt_vox(void); // BLE PTT press without the PTT latch
void bluetooth_ptt_set_vox(bool on);
bool bluetooth_ptt_down(void);

/* HF slave-mode phone controls (AT+AGHF=1) */

void bluetooth_hf_command(const char *command);

/* Transparent CPS data */

void bluetooth_write_data(const uint8_t *data, uint32_t length); // AT+DATA=00
void bluetooth_cps_reply(const uint8_t *data, uint32_t length);  // reply on the request's channel
void bluetooth_adata_send(bool from_slave, const uint8_t *data, uint32_t length); // AT+ADATA=00/01
void bluetooth_module_command(const char *command); // AT+Z=1 / AT+Z=2 / etc.
const char *bluetooth_last_event(void);

#endif
