#pragma once
#include <stdint.h>
#include "vterm.h"

// Sunton ESP32-8048S0xxC display dimensions (800x480 @ 8x16 font)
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

// ============================================================================
// Screen mode API (graphics mode support)
// ============================================================================

// Screen modes (DOS-compatible constants, matching breezy_rgb_lcd)
typedef enum {
    MY_SM_TEXT   = 3,       // Text mode (100x30 chars)
    MY_SM_VGA13H = 0x13,   // VGA mode 13h: 320x200 @ 8bpp (256 colors)
} my_screen_mode_t;

// Switch screen mode. Returns 0 on success, -1 on failure.
int my_display_set_mode(my_screen_mode_t mode);

// Get current screen mode.
my_screen_mode_t my_display_get_mode(void);

// Graphics framebuffer (only valid in graphics modes)
uint8_t *my_display_get_framebuffer(void);    // Returns NULL in text mode
int my_display_get_fb_width(void);            // Returns current framebuffer width (0 in text mode)
int my_display_get_fb_height(void);           // Returns current framebuffer height (0 in text mode)

// VGA 256-color palette (only used in graphics modes)
void my_display_set_vga_palette(const uint16_t palette[256]);
void my_display_set_vga_palette_entry(int index, uint16_t rgb565);
uint16_t my_display_get_vga_palette_entry(int index);

// VSYNC synchronization (only used in graphics modes)
// Block until next vertical blank
void my_display_wait_vsync(void);

// ============================================================================
// Graphics primitives (operate on current framebuffer)
// ============================================================================

// Clear entire framebuffer to a single color
void my_gfx_clear(uint8_t color);

// Single pixel (with bounds checking)
void my_gfx_pixel(int x, int y, uint8_t color);

// Fast horizontal line
void my_gfx_hline(int x, int y, int w, uint8_t color);

// Fast vertical line
void my_gfx_vline(int x, int y, int h, uint8_t color);

// Rectangle outline
void my_gfx_rect(int x, int y, int w, int h, uint8_t color);

// Filled rectangle
void my_gfx_rectfill(int x, int y, int w, int h, uint8_t color);

// ============================================================================
// Callbacks for console integration during mode switches
// ============================================================================

typedef struct {
    // Enter graphics mode: save text state, redirect console, etc.
    // Return 0 on success, non-zero to abort mode switch.
    int (*enter_graphics)(void);

    // Exit graphics mode: restore text state and console routing.
    void (*exit_graphics)(void);

    // After exiting graphics, return the vterm buffer pointer to re-link.
    vterm_cell_t *(*get_text_buffer)(void);

    // After exiting graphics, flush stale input (optional).
    void (*flush_input)(void);
} my_display_callbacks_t;

void my_display_set_callbacks(const my_display_callbacks_t *cb);
