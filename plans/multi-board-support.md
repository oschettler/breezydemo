# Multi-Board Support Plan

## Overview

Add compile-time board selection to support both:
- **ESP32-8048S070C** (7-inch display) - current default
- **ESP32-8048S043C** (4.3-inch display) - new target

Both boards share the same 800x480 resolution but have different GPIO pin mappings and timing parameters.

## Board Comparison

| Feature | ESP32-8048S070C | ESP32-8048S043C |
|---------|-----------------|-----------------|
| Display Size | 7 inch | 4.3 inch |
| Resolution | 800x480 | 800x480 |
| Panel Controller | RGB | ST7262 |
| Pixel Clock | 12 MHz | 12.5 MHz |
| Backlight GPIO | 2 | 2 |
| HSYNC GPIO | 39 | 39 |
| VSYNC GPIO | 40 | 41 |
| DE GPIO | 41 | 40 |
| PCLK GPIO | 42 | 42 |

### Timing Parameters

| Parameter | ESP32-8048S070C | ESP32-8048S043C |
|-----------|-----------------|-----------------|
| HSYNC pulse width | 2 | 4 |
| HSYNC back porch | 43 | 8 |
| HSYNC front porch | 8 | 8 |
| VSYNC pulse width | 2 | 4 |
| VSYNC back porch | 12 | 8 |
| VSYNC front porch | 8 | 8 |

### Data Pin Mapping

**ESP32-8048S070C:**
```
B0-B4: 15, 7, 6, 5, 4
G0-G5: 9, 46, 3, 8, 16, 1
R0-R4: 14, 21, 47, 48, 45
```

**ESP32-8048S043C:**
```
R0-R4: 8, 3, 46, 9, 1
G0-G5: 5, 6, 7, 15, 16, 4
B0-B4: 45, 48, 47, 21, 14
```

## Implementation Strategy

Use compile-time `#ifdef` blocks with a board selection define:

```c
// Board selection - define ONE of these in sdkconfig or CMakeLists.txt
// #define BOARD_ESP32_8048S070C  // 7-inch display (default)
// #define BOARD_ESP32_8048S043C  // 4.3-inch display
```

### Changes Required

1. **[`main/my_display.c`](main/my_display.c)** - Add conditional compilation for:
   - GPIO pin definitions
   - Timing parameters
   - Panel configuration

2. **[`sdkconfig.defaults`](sdkconfig.defaults)** - Add board selection config option

3. **[`CMakeLists.txt`](CMakeLists.txt)** or **Kconfig** - Add board selection menu

## Code Structure

```c
// ============ Board Selection ============
#if defined(BOARD_ESP32_8048S043C)
    // 4.3-inch display configuration
    #define BOARD_NAME "ESP32-8048S043C"
    #define PCLK_HZ         (12500000)  // 12.5 MHz
    #define HSYNC_GPIO      39
    #define VSYNC_GPIO      41
    #define DE_GPIO         40
    #define PCLK_GPIO       42
    #define HSYNC_PULSE     4
    #define HSYNC_BACK      8
    #define HSYNC_FRONT     8
    #define VSYNC_PULSE     4
    #define VSYNC_BACK      8
    #define VSYNC_FRONT     8
    // Data pins: R0-R4, G0-G5, B0-B4
    #define DATA_PINS {8, 3, 46, 9, 1, 5, 6, 7, 15, 16, 4, 45, 48, 47, 21, 14}
#else
    // Default: 7-inch display (ESP32-8048S070C)
    #define BOARD_NAME "ESP32-8048S070C"
    #define PCLK_HZ         (12000000)  // 12 MHz
    #define HSYNC_GPIO      39
    #define VSYNC_GPIO      40
    #define DE_GPIO         41
    #define PCLK_GPIO       42
    #define HSYNC_PULSE     2
    #define HSYNC_BACK      43
    #define HSYNC_FRONT     8
    #define VSYNC_PULSE     2
    #define VSYNC_BACK      12
    #define VSYNC_FRONT     8
    // Data pins: B0-B4, G0-G5, R0-R4
    #define DATA_PINS {15, 7, 6, 5, 4, 9, 46, 3, 8, 16, 1, 14, 21, 47, 48, 45}
#endif
```

## Build Instructions

### For ESP32-8048S070C (7-inch, default):
```bash
idf.py build
```

### For ESP32-8048S043C (4.3-inch):
```bash
idf.py -D BOARD_ESP32_8048S043C=1 build
```

Or add to `sdkconfig.defaults`:
```
CONFIG_BOARD_ESP32_8048S043C=y
```

## Testing Checklist

- [ ] ESP32-8048S070C still works after changes
- [ ] ESP32-8048S043C displays correctly
- [ ] Backlight works on both boards
- [ ] Text rendering correct on both
- [ ] Bluetooth keyboard works on both
