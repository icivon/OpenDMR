# OpenDMR bring-up (Baofeng DM-32UV, SoC HR_C7000 / CK803S), Baofeng bootloader layout (app at 0x0300C000).
#
#   make     -> build/opendmr.bin, written over the cable by the running firmware:
#               python ../tools/debug/fw_update.py
#               (or build/opendmr_BFUV32.bin in the stock update mode, PTT+SK1, with the stock
#               firmware loader)
#   make clean
#
# The Windows CDS toolchain may be on PATH; Linux builds use toolchain/bin when present.

ifeq ($(origin CROSS),undefined)
ifneq ($(wildcard ../toolchain/bin/csky-unknown-elf-gcc),)
CROSS := ../toolchain/bin/csky-unknown-elf-
else
CROSS := csky-elfabiv2-
endif
endif
CC      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
OBJDUMP := $(CROSS)objdump
READELF := $(CROSS)readelf
SIZE    := $(CROSS)size

BUILD   := build
TARGET  := $(BUILD)/opendmr

# Board selection: "make BOARD=dm36" (or BOARD=36) builds the DM-36 map from
# src/board/. The default stays DM-32UV; shared sources keep their DM-32 values.
BOARD   ?= dm32
ifeq ($(BOARD),36)
override BOARD := dm36
endif
ifeq ($(BOARD),dm36)
TARGET       := $(BUILD)/opendmr_dm36
BOARD_CFLAGS := -DBOARD_DM36
endif

CPU     := -mcpu=ck803s
# Our AMBE+2 vocoder lives in the research tree (vocoder/c/ambe) and is built from there
VOCODER := ../vocoder/c/ambe
# P25 (p25-core, the p25/ submodule): its air interface and IMBE frame layer, built from there
P25CORE := ../p25/c
P25_SRCS := $(P25CORE)/p25/p25_fec.c $(P25CORE)/p25/p25_frame.c $(P25CORE)/p25/p25_tsbk.c $(P25CORE)/p25/p25_trunking.c \
            $(P25CORE)/imbe/imbe_frame.c \
            $(P25CORE)/imbe/imbe_parms.c $(P25CORE)/imbe/imbe_dec.c $(P25CORE)/imbe/imbe_tables.c             $(P25CORE)/imbe/imbe_enc.c $(P25CORE)/imbe/imbe_ana.c $(P25CORE)/imbe/imbe_ana_tables.c
INCDIRS := board $(VOCODER) $(P25CORE)/p25 $(P25CORE)/imbe config hal drivers dmr graphics graphics/fonts ui ui/text ui/widgets services app freertos/include freertos/portable/CK803
CFLAGS  := $(CPU) $(BOARD_CFLAGS) $(addprefix -I,$(INCDIRS)) -O2 -Wall -ffunction-sections -fdata-sections -MMD -MP
# Debug: every received AMBE frame to the data flash (services/rx_capture.h, read with tools/debug/rx_capture.py):
# make clean && make RX_CAPTURE=1. Off by default (9 KB of RAM, writes below the window)
ifeq ($(RX_CAPTURE),1)
CFLAGS  += -DRX_CAPTURE
endif
ASFLAGS := $(CPU) $(addprefix -I,$(INCDIRS)) -MMD -MP
# make clean && make DELAY_LOG=1: only the delay log (p25_radio.c p25_ev, 64 events; tools/debug/voice_delay.py), for
# when the whole DEBUG build doesn't fit the RAM
ifeq ($(DELAY_LOG),1)
CFLAGS  += -DOPENDMR_DELAY_LOG
endif
# make clean && make DEBUG=1: the logs and the test functions of tools/debug kept (the mic levels, the P25 tap,
# capture, transmit log and transmit test, the NXDN AF capture, the DMR transmit trace, the vocoder benches). Off by
# default: their rings are 1 entry long and the functions only called over the cable are left out (some 26 KB of RAM)
ifeq ($(DEBUG),1)
CFLAGS  += -DOPENDMR_DEBUG -DC2DEC_PROFILE
DEBUG_KEEP := -Wl,--undefined=vocoder_bench -Wl,--undefined=p25_phy_capture -Wl,--undefined=p25_phy_stop \
              -Wl,--undefined=p25_phy_tx_test -Wl,--undefined=nxdn_af_capture -Wl,--undefined=imbe_enc_test
endif
LDFLAGS := $(CPU) -nostartfiles -Wl,--gc-sections -Wl,--undefined=serial_update_marker $(DEBUG_KEEP) \
           -Wl,-Map,$(TARGET).map -T ckcpu.ld

# dm36_fm_probe() is only reachable from the debug link, so gc-sections would drop it.
ifeq ($(BOARD),dm36)
LDFLAGS += -Wl,--undefined=dm36_fm_probe -Wl,--undefined=dm36_fm_i2c_scan -Wl,--undefined=dm36_fm_mux_sweep -Wl,--undefined=uart2_loopback_test
endif
LIBS    := -lm -lc -lgcc

# Layers, see docs/architecture.md
SRCDIRS := startup freertos freertos/portable/CK803 hal drivers dmr graphics graphics/fonts graphics/themes ui ui/text ui/widgets services app
C_SRCS  := $(foreach d,$(SRCDIRS),$(wildcard $(d)/*.c))
ifeq ($(BOARD),dm36)
# DM-36 sources live only in board/dm36/; the transceiver driver is the DM-36's own (its FD6818B values, on
# the upstream transceiver driver layer), so the shared FD6818 drivers stay untouched and upstream merges
# stay conflict-free.
C_SRCS  := $(filter-out services/gps.c drivers/trx_fd6818.c drivers/trx_fd6818b.c,$(C_SRCS)) \
           board/gps_stub.c board/dm36/trx_dm36.c board/dm36/uart2_dm36.c board/dm36/bluetooth.c \
           board/dm36/fm_probe.c
endif
S_SRCS  := $(foreach d,$(SRCDIRS),$(wildcard $(d)/*.S))
OBJS    := $(addprefix $(BUILD)/,$(C_SRCS:.c=.o) $(S_SRCS:.S=.o))            $(patsubst $(VOCODER)/%.c,$(BUILD)/vocoder/%.o,$(wildcard $(VOCODER)/*.c)) \
           $(patsubst $(P25CORE)/%.c,$(BUILD)/p25/%.o,$(P25_SRCS))

all: $(TARGET)_BFUV32.bin $(TARGET).elf.asm check-cpu
	$(SIZE) $(TARGET).elf

# The image must be CK803S code, and the check looks at the ELF because -mcpu alone is not enough: a toolchain without
# the gcc driver (hand-built cc1 + as + ld wrappers) loses -mcpu and the multilib, links the ck810 libc/libgcc, whose
# mulu / mulua / mfhi / mflo / mthi / mtlo the CK803S cannot run, and the radio resets in a loop at boot. A warning
# with ALLOW_WRONG_CPU=1 (a deliberate other target), an error otherwise, before the image can be flashed.
check-cpu: $(TARGET).elf
	@cpu=$$($(READELF) -A $< | sed -n 's/.*Tag_CSKY_CPU_NAME:[[:space:]]*"\([^"]*\)".*/\1/p'); \
	if [ "$$cpu" = "ck803s" ]; then \
	  echo "  CPU: $$cpu, multilib $$($(CC) $(CPU) -print-multi-directory)"; \
	elif [ "$(ALLOW_WRONG_CPU)" = "1" ]; then \
	  echo "  WARNING: $< is $$cpu code, not ck803s (ALLOW_WRONG_CPU=1): the CK803S may not run it"; \
	else \
	  echo "  ERROR: $< is $$cpu code, not ck803s: the CK803S cannot run it."; \
	  echo "  The toolchain lost $(CPU) or links another multilib (README, \"Building\": the"; \
	  echo "  csky-elfabiv2-gcc driver of the Xuantie-800 CDS is needed, toolchain/MinGW)."; \
	  echo "  ALLOW_WRONG_CPU=1 builds it anyway, as a warning."; \
	  exit 1; \
	fi

$(BUILD)/services/timezone_data.o: services/timezone-data/tzdb.bin

$(TARGET).elf: $(OBJS) ckcpu.ld
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LIBS)

# Nothing to flash is made before the check passes
$(TARGET).bin: $(TARGET).elf check-cpu
	$(OBJCOPY) -O binary $< $@

# 256-byte header: 0xFF padding, "END" at 0xFD. The DM-36 stock loader expects "BFUV36-V1"
# (the original DM36.NRFB.01.026 package); keep the DM-32 name "BFUV32-V2".
ifeq ($(BOARD),dm36)
FW_HEADER := BFUV36-V1
else
FW_HEADER := BFUV32-V2
endif
$(TARGET)_BFUV32.bin: $(TARGET).bin
	(printf '$(FW_HEADER)'; head -c 244 /dev/zero | tr '\000' '\377'; printf 'END'; cat $<) > $@

$(TARGET).elf.asm: $(TARGET).elf
	$(OBJDUMP) -d $< > $@

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/vocoder/%.o: $(VOCODER)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DAMBE_PROFILE '-DAMBE_RAM_DATA=__attribute__((section(".vocoder_rodata")))' -c -o $@ $<

# the IMBE tables of the hot loops into the P25 overlay (ckcpu.ld .p25_overlay)
$(BUILD)/p25/%.o: $(P25CORE)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) '-DIMBE_RAM_DATA=__attribute__((section(".p25_rodata")))' -c -o $@ $<

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c -o $@ $<

# The firmware information shows the git version and the build time: built every time. cable_link.c embeds the same
# version for the radio info the CPS reads, so it is built every time too (the flag changes with git, which make does
# not see)
GITVERSION := $(shell git rev-parse --short HEAD 2>/dev/null)
$(BUILD)/app/firmware_info.o $(BUILD)/services/cable_link.o $(BUILD)/services/debug_log.o: CFLAGS += $(if $(GITVERSION),-DGITVERSION=$(GITVERSION))
$(BUILD)/app/firmware_info.o $(BUILD)/services/cable_link.o $(BUILD)/services/debug_log.o: FORCE

clean:
	rm -rf $(BUILD)

-include $(OBJS:.o=.d)

.PHONY: all clean check-cpu FORCE
FORCE:
