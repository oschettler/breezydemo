# Adaptation for Sunton ESP32-8048S070C Display

## Status: ✅ COMPLETE

All code changes have been implemented. This document describes what was changed and how to build/flash the firmware.

## Overview

This document details the changes made to run the BreezyBox shell demo on the **Sunton ESP32-8048S070C** (7-inch display) instead of the original Waveshare ESP32-S3-Touch-LCD-7B board.

## Current vs Target Hardware

| Feature | Current (Waveshare) | Target (Sunton ESP32-8048S070C) |
|---------|---------------------|----------------------------------|
| Resolution | 1024x600 | 800x480 |
| Display Interface | RGB565 (16-bit) | RGB565 (16-bit) |
| Touch Controller | Unknown | GT911 (I2C) |
| Backlight | Unknown | PWM on GPIO 2 |
| PSRAM | Yes (Octal) | Yes (Octal) |
| Flash | 16MB | 16MB |

## Changes Required

### 1. Display Driver Updates ([`main/my_display.c`](main/my_display.c))

The main changes are in the display configuration:

#### Resolution and Text Grid
```c
// Current values:
#define SCREEN_WIDTH    1024
#define SCREEN_HEIGHT   600
#define TEXT_COLS       128  // 1024 / 8
#define TEXT_ROWS       37   // 600 / 16 (with some margin)

// New values for 800x480:
#define SCREEN_WIDTH    800
#define SCREEN_HEIGHT   480
#define TEXT_COLS       100  // 800 / 8
#define TEXT_ROWS       30   // 480 / 16
```

#### GPIO Pin Mapping
The RGB panel GPIO pins need to be updated based on the Sunton board schematic:

```c
// Current Waveshare pins:
.hsync_gpio_num = 46,
.vsync_gpio_num = 3,
.de_gpio_num = 5,
.pclk_gpio_num = 7,
.data_gpio_nums = {14, 38, 18, 17, 10, 39, 0, 45, 48, 47, 21, 1, 2, 42, 41, 40},

// New Sunton ESP32-8048S070C pins:
.hsync_gpio_num = 39,
.vsync_gpio_num = 40,
.de_gpio_num = 41,
.pclk_gpio_num = 42,
.data_gpio_nums = {
    // B0-B4 (Blue 5 bits)
    15, 7, 6, 5, 4,
    // G0-G5 (Green 6 bits)  
    9, 46, 3, 8, 16, 1,
    // R0-R4 (Red 5 bits)
    14, 21, 47, 48, 45
},
```

#### Timing Parameters
The timing parameters need adjustment for the 800x480 panel:

```c
.timings = {
    .pclk_hz = 12000000,  // 12MHz (from LovyanGFX config)
    .h_res = 800,
    .v_res = 480,
    .hsync_pulse_width = 2,
    .hsync_back_porch = 43,
    .hsync_front_porch = 8,
    .vsync_pulse_width = 2,
    .vsync_back_porch = 12,
    .vsync_front_porch = 8,
    .flags.pclk_active_neg = 0,  // pclk_idle_high = 1 means active low
},
```

### 2. Backlight Control (Optional Enhancement)

The Sunton board has PWM backlight control on GPIO 2. Currently not implemented but could be added:

```c
// In my_display_init():
#define BACKLIGHT_GPIO 2

// Configure PWM for backlight
ledc_timer_config_t timer_conf = {
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .duty_resolution = LEDC_TIMER_8_BIT,
    .timer_num = LEDC_TIMER_0,
    .freq_hz = 1000,
};
ledc_timer_config(&timer_conf);

ledc_channel_config_t channel_conf = {
    .gpio_num = BACKLIGHT_GPIO,
    .speed_mode = LEDC_LOW_SPEED_MODE,
    .channel = LEDC_CHANNEL_0,
    .timer_sel = LEDC_TIMER_0,
    .duty = 255,  // Full brightness
};
ledc_channel_config(&channel_conf);
```

### 3. Bluetooth Keyboard Support

**Good news:** The Bluetooth keyboard support is already fully implemented in [`main/bt_keyboard.c`](main/bt_keyboard.c)!

The code already supports:
- BLE HID keyboard scanning and pairing
- US keyboard layout (see [`HID_MAP`](main/bt_keyboard.c:65) and [`HID_MAP_SHIFT`](main/bt_keyboard.c:71))
- Special keys (arrows, F1-F12, Home, End, etc.)
- Automatic reconnection to paired keyboards
- Bond storage in NVS

**Commands available:**
- `btscan` - Scan for BLE keyboards
- `btconnect` - Connect to a found keyboard
- `btstatus` - Check connection status
- `btclear` - Clear saved bonds

### 4. sdkconfig.defaults Updates

The current [`sdkconfig.defaults`](sdkconfig.defaults) should work as-is since both boards use:
- ESP32-S3
- 16MB Flash
- Octal PSRAM
- NimBLE for Bluetooth

No changes required.

## Build Instructions

### Prerequisites

1. **Install ESP-IDF v5.5** (or compatible version):
   ```bash
   mkdir -p ~/esp
   cd ~/esp
   git clone -b v5.5 --recursive https://github.com/espressif/esp-idf.git
   cd esp-idf
   ./install.sh esp32s3
   ```

2. **Source the ESP-IDF environment** (do this in each new terminal):
   ```bash
   . ~/esp/esp-idf/export.sh
   ```

### Build and Flash

```bash
cd /path/to/breezydemo

# Build the firmware
idf.py build

# Flash to the device (connect via USB)
idf.py -p /dev/ttyUSB0 flash

# Monitor serial output
idf.py -p /dev/ttyUSB0 monitor

# Or all in one command:
idf.py -p /dev/ttyUSB0 flash monitor
```

**Note:** Replace `/dev/ttyUSB0` with your actual serial port (e.g., `/dev/ttyACM0` on some systems, or `COM3` on Windows).

## Changes Made (Summary)

The following files were modified:

1. **[`main/my_display.c`](main/my_display.c)** - Display driver
   - Resolution: 1024x600 → 800x480
   - Text grid: 128x37 → 100x30 characters
   - GPIO pins updated for Sunton board
   - Timing parameters adjusted
   - Added backlight PWM control on GPIO 2

2. **[`main/my_display.h`](main/my_display.h)** - Header file
   - Updated DISPLAY_COLS/DISPLAY_ROWS constants
   - Added `my_display_set_brightness()` function declaration

3. **[`main/main.c`](main/main.c)** - Main application
   - Added `brightness` command for backlight control

## New Commands

In addition to the existing commands, a new command was added:

- `brightness <0-255>` - Set display backlight brightness (0=off, 255=full)

## Architecture Diagram

```mermaid
graph TB
    subgraph Hardware
        ESP32S3[ESP32-S3]
        LCD[800x480 RGB LCD]
        BT[Bluetooth Radio]
        KB[BLE Keyboard]
    end
    
    subgraph Software
        main[main.c]
        display[my_display.c]
        console[my_console_io.c]
        bt_kbd[bt_keyboard.c]
        vterm[vterm - BreezyBox]
        shell[BreezyBox Shell]
    end
    
    KB -->|BLE HID| BT
    BT -->|NimBLE| bt_kbd
    bt_kbd -->|Characters| console
    console -->|Input| vterm
    vterm -->|Output| console
    console -->|Cell Buffer| display
    display -->|RGB DMA| LCD
    shell -->|stdio| vterm
    main --> display
    main --> console
    main --> bt_kbd
    main --> shell
```

## Data Flow

```mermaid
sequenceDiagram
    participant KB as BLE Keyboard
    participant BT as bt_keyboard.c
    participant CON as my_console_io.c
    participant VT as vterm
    participant DISP as my_display.c
    participant LCD as RGB LCD
    
    KB->>BT: HID Key Report
    BT->>CON: my_console_bt_receive char
    CON->>VT: vterm_input_feed char
    VT->>VT: Process input
    VT->>CON: vterm_write output
    CON->>DISP: Update cell buffer
    DISP->>LCD: DMA bounce buffer render
```

## Risk Assessment

| Risk | Likelihood | Impact | Mitigation |
|------|------------|--------|------------|
| GPIO pin mismatch | Medium | High | Double-check against board schematic |
| Timing issues causing flicker | Medium | Medium | Adjust pclk_hz and porch values |
| PSRAM allocation issues | Low | Medium | Already configured for PSRAM |
| BT keyboard compatibility | Low | Low | Standard BLE HID protocol |

## Testing Checklist

- [ ] Display initializes without errors
- [ ] Text renders correctly at 100x30 characters
- [ ] Colors display correctly (run `colortest`)
- [ ] Cursor blinks properly
- [ ] USB serial console works
- [ ] `btscan` finds BLE keyboards
- [ ] Keyboard pairs successfully
- [ ] All keys work correctly (run `keytest`)
- [ ] Special keys (arrows, F-keys) work
- [ ] Shell commands execute properly

## Summary

The adaptation is straightforward since:
1. Both boards use ESP32-S3 with similar capabilities
2. Both use RGB parallel interface (just different pins)
3. Bluetooth keyboard support is already complete
4. The US keyboard layout is already implemented

The main work is updating the GPIO pin mapping and timing parameters in [`my_display.c`](main/my_display.c).
