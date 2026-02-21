#pragma once
#include <stdint.h>
#include "vterm.h"

// Sunton ESP32-8048S070C display dimensions (800x480 @ 8x16 font)
#define DISPLAY_COLS 100
#define DISPLAY_ROWS 30

void my_display_init(void);
void my_display_set_buffer(vterm_cell_t *cells);

// Palette support - call after vterm_set_palette*() to update display LUT
void my_display_refresh_palette(void);

// Cursor support - set position for blinking underscore cursor
// Pass col=-1 or row=-1 to hide cursor
void my_display_set_cursor(int col, int row);

// Snapshot the live vterm buffer into the display's render buffer.
// Call after each write() to ensure the display shows a consistent frame.
// This prevents tearing when full-screen apps redraw rapidly.
void my_display_snapshot(void);

// Backlight brightness control (0-255)
void my_display_set_brightness(uint8_t brightness);
