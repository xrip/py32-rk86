CC      := arm-none-eabi-gcc
OBJCOPY := arm-none-eabi-objcopy
SIZE    := arm-none-eabi-size

# Video standard: PAL (50 Hz, default) or NTSC (60 Hz).
STANDARD ?= PAL

ifeq ($(STANDARD),NTSC)
PAL_FLAG := 0
else
PAL_FLAG := 1
endif

BUILD_DIR := build
TARGET    := $(BUILD_DIR)/py32_rk86

CFLAGS := -mcpu=cortex-m0plus -mthumb -O2 -std=c11 \
          -ffreestanding -ffunction-sections -fdata-sections \
          -Wall -Wextra -Werror \
          -DRK86_STANDARD_PAL=$(PAL_FLAG)

ASFLAGS := -mcpu=cortex-m0plus -mthumb
LDFLAGS := -mcpu=cortex-m0plus -mthumb -Tpy32f003f18.ld \
           -nostdlib -Wl,--gc-sections -Wl,-Map=$(TARGET).map

OBJS := $(BUILD_DIR)/main.o \
        $(BUILD_DIR)/rk86_cvbs_py32.o \
        $(BUILD_DIR)/i8080_m0.o \
        $(BUILD_DIR)/rk86_rom.o

ifeq ($(OS),Windows_NT)
MKDIR_P = if not exist $(subst /,\,$(1)) mkdir $(subst /,\,$(1))
RM_RF   = if exist $(subst /,\,$(1)) rmdir /s /q $(subst /,\,$(1))
else
MKDIR_P = mkdir -p $(1)
RM_RF   = rm -rf $(1)
endif

.PHONY: all clean

all: $(TARGET).elf $(TARGET).bin $(TARGET).hex
	$(SIZE) $(TARGET).elf

$(BUILD_DIR):
	$(call MKDIR_P,$(BUILD_DIR))

$(BUILD_DIR)/main.o: main.c py32f003_regs.h rk86_video.h rk86_games.h i8080_m0.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/rk86_cvbs_py32.o: rk86_cvbs_py32.c py32f003_regs.h rk86_video.h rk86_font4x8.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/i8080_m0.o: i8080_m0.S | $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/rk86_rom.o: rk86_rom.S mon32.bin | $(BUILD_DIR)
	$(CC) $(ASFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJS) py32f003f18.ld
	$(CC) $(OBJS) $(LDFLAGS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TARGET).hex: $(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

clean:
	$(call RM_RF,$(BUILD_DIR))
