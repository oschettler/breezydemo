/*
* my_display.c - Tuned Text Renderer (Double-Buffered) with Graphics Mode
*
* Uses a render snapshot buffer to prevent tearing.
* The vterm writes to its live IRAM buffer; after each write() call,
* the console layer snapshots it into a separate render buffer.
* The display's bounce-buffer callback reads only from the snapshot,
* ensuring it never sees a partially-updated frame.
*
* Optimized for 32-bit reads with 2-byte aligned cells.
* Uses vterm's configurable 16-color palette.
*
* Graphics mode: VGA 320x200 @ 8bpp with 256-color palette,
* upscaled 2x to 640x400 and centered on the 800x480 panel.
*
* Supports multiple Sunton ESP32-S3 display boards:
*   - ESP32-8048S070C (7-inch, default)
*   - ESP32-8048S043C (4.3-inch)
*
* Select board by defining BOARD_ESP32_8048S043C before including this file,
* or via CMake: idf.py -D BOARD_ESP32_8048S043C=1 build
*/

#include "my_display.h"
#include "vterm.h"
#include "esp_log.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_memory_utils.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>

static const char *TAG = "display";

// ============================================================================
// Board-specific configuration
// ============================================================================

#if defined(BOARD_ESP32_8048S043C)
// ----------------------------------------------------------------------------
// ESP32-8048S043C (4.3-inch display)
// Based on: https://github.com/rzeldent/platformio-espressif32-sunton
// ----------------------------------------------------------------------------
#define BOARD_NAME          "ESP32-8048S043C"
#define PCLK_HZ             (12500000)  // 12.5 MHz

// Control pins
#define HSYNC_GPIO          39
#define VSYNC_GPIO          41
#define DE_GPIO             40
#define PCLK_GPIO           42

// Timing parameters (from platformio-espressif32-sunton)
#define HSYNC_PULSE_WIDTH   4
#define HSYNC_BACK_PORCH    8
#define HSYNC_FRONT_PORCH   8
#define VSYNC_PULSE_WIDTH   4
#define VSYNC_BACK_PORCH    8
#define VSYNC_FRONT_PORCH   8
#define PCLK_ACTIVE_NEG     1   // ST7262 panel needs active-low pixel clock
#define PCLK_IDLE_HIGH      0
#define HSYNC_IDLE_LOW      0
#define VSYNC_IDLE_LOW      0

// Data pins: R0-R4, G0-G5, B0-B4 (RGB565 - 16 pins)
#define DATA_GPIO_R0        8
#define DATA_GPIO_R1        3
#define DATA_GPIO_R2        46
#define DATA_GPIO_R3        9
#define DATA_GPIO_R4        1
#define DATA_GPIO_G0        5
#define DATA_GPIO_G1        6
#define DATA_GPIO_G2        7
#define DATA_GPIO_G3        15
#define DATA_GPIO_G4        16
#define DATA_GPIO_G5        4
#define DATA_GPIO_B0        45
#define DATA_GPIO_B1        48
#define DATA_GPIO_B2        47
#define DATA_GPIO_B3        21
#define DATA_GPIO_B4        14

#else
// ----------------------------------------------------------------------------
// ESP32-8048S070C (7-inch display) - DEFAULT
// Based on: https://www.haraldkreuzer.net/aktuelles/erste-schritte-mit-dem-sunton-esp32-s3-7-zoll-display-lovyangfx-und-lvgl
// ----------------------------------------------------------------------------
#define BOARD_NAME          "ESP32-8048S070C"
#define PCLK_HZ             (12000000)  // 12 MHz

// Control pins
#define HSYNC_GPIO          39
#define VSYNC_GPIO          40
#define DE_GPIO             41
#define PCLK_GPIO           42

// Timing parameters
#define HSYNC_PULSE_WIDTH   2
#define HSYNC_BACK_PORCH    43
#define HSYNC_FRONT_PORCH   8
#define VSYNC_PULSE_WIDTH   2
#define VSYNC_BACK_PORCH    12
#define VSYNC_FRONT_PORCH   8
#define PCLK_ACTIVE_NEG     0

// Data pins: B0-B4, G0-G5, R0-R4 (RGB565 - 16 pins)
#define DATA_GPIO_B0        15
#define DATA_GPIO_B1        7
#define DATA_GPIO_B2        6
#define DATA_GPIO_B3        5
#define DATA_GPIO_B4        4
#define DATA_GPIO_G0        9
#define DATA_GPIO_G1        46
#define DATA_GPIO_G2        3
#define DATA_GPIO_G3        8
#define DATA_GPIO_G4        16
#define DATA_GPIO_G5        1
#define DATA_GPIO_R0        14
#define DATA_GPIO_R1        21
#define DATA_GPIO_R2        47
#define DATA_GPIO_R3        48
#define DATA_GPIO_R4        45

#endif // Board selection

// ============================================================================
// Common display configuration (same for all 800x480 boards)
// ============================================================================
#define SCREEN_WIDTH    800
#define SCREEN_HEIGHT   480
#define BOUNCE_HEIGHT_PX 10
#define FONT_WIDTH      8
#define FONT_HEIGHT     16
#define TEXT_COLS       100   // 800 / 8
#define TEXT_ROWS       30    // 480 / 16

// Graphics mode constants - VGA 13h (320x200)
#define GFX_VGA_WIDTH   320
#define GFX_VGA_HEIGHT  200
#define GFX_VGA_SIZE    (GFX_VGA_WIDTH * GFX_VGA_HEIGHT)  // 64000 bytes
#define GFX_VGA_SCALE   2      // 2x upscale: 320*2=640, 200*2=400
#define GFX_VGA_MARGIN_X 80    // (800 - 640) / 2 = 80 pixels black margin each side
#define GFX_VGA_MARGIN_Y 40    // (480 - 400) / 2 = 40 pixels black margin top/bottom

// Current mode dimensions (set during mode switch)
static int s_gfx_width = 0;
static int s_gfx_height = 0;
static int s_gfx_scale = 0;
static int s_gfx_margin_x = 0;
static int s_gfx_margin_y = 0;

// Backlight PWM configuration (same for all boards)
#define BACKLIGHT_GPIO      2
#define BACKLIGHT_LEDC_CH   LEDC_CHANNEL_0
#define BACKLIGHT_LEDC_TIMER LEDC_TIMER_0

// Pointer to external buffer (managed by vterm) - the "live" buffer
static vterm_cell_t *s_display_buffer = NULL;

// Render snapshot buffer - display reads ONLY from this copy
// Allocated in IRAM for fast ISR access, updated by my_display_snapshot()
static vterm_cell_t *s_render_buffer = NULL;

static esp_lcd_panel_handle_t panel_handle = NULL;

// Screen mode state
static my_screen_mode_t s_screen_mode = MY_SM_TEXT;
static uint8_t *s_graphics_framebuffer = NULL;

// VSYNC synchronization
static SemaphoreHandle_t s_vsync_sem = NULL;
static volatile bool s_waiting_for_vsync = false;

// Cursor state (volatile for IRAM callback access)
static volatile int s_cursor_col = -1;  // -1 = hidden
static volatile int s_cursor_row = -1;
static uint32_t s_frame_count = 0;

// LUTs
static uint8_t font_ram[256][16];
static uint32_t BYTE_MASKS[256][4];
static const uint32_t MASK_LUT[4] = { 0x00000000, 0xFFFF0000, 0x0000FFFF, 0xFFFFFFFF };

// ATTR_LUT: precomputed bg32 and xor32 for each attribute byte
// ATTR_LUT[attr][0] = bg32, ATTR_LUT[attr][1] = xor32
static uint32_t ATTR_LUT[256][2];

// VGA 256-color palette (RGB565)
static uint16_t s_vga_palette[256];

// External font data
extern const uint8_t terminus16_glyph_bitmap[];

// Callbacks for console integration (optional)
static const my_display_callbacks_t *s_callbacks = NULL;

// Standard 16 CGA colors (RGB565)
static const uint16_t s_cga_colors[16] = {
    0x0000, // 0: Black
    0x0015, // 1: Blue
    0x0540, // 2: Green
    0x0555, // 3: Cyan
    0xA800, // 4: Red
    0xA815, // 5: Magenta
    0xA520, // 6: Brown (dark yellow)
    0xAD55, // 7: Light Gray
    0x52AA, // 8: Dark Gray
    0x52BF, // 9: Light Blue
    0x57EA, // 10: Light Green
    0x57FF, // 11: Light Cyan
    0xFAAA, // 12: Light Red
    0xFABF, // 13: Light Magenta
    0xFFE0, // 14: Yellow
    0xFFFF, // 15: White
};

static void init_vga_palette(void)
{
    // Copy CGA colors to first 16 entries
    memcpy(s_vga_palette, s_cga_colors, sizeof(s_cga_colors));

    // Generate 6x6x6 color cube for indices 16-231
    int idx = 16;
    for (int r = 0; r < 6; r++) {
        for (int g = 0; g < 6; g++) {
            for (int b = 0; b < 6; b++) {
                uint16_t r5 = (r * 51 * 31) / 255;
                uint16_t g6 = (g * 51 * 63) / 255;
                uint16_t b5 = (b * 51 * 31) / 255;
                s_vga_palette[idx++] = (r5 << 11) | (g6 << 5) | b5;
            }
        }
    }

    // Generate 24-step grayscale for indices 232-255
    for (int i = 0; i < 24; i++) {
        int gray = 8 + i * 10;
        uint16_t g5 = (gray * 31) / 255;
        uint16_t g6 = (gray * 63) / 255;
        s_vga_palette[232 + i] = (g5 << 11) | (g6 << 5) | g5;
    }
}

static int allocate_graphics_framebuffer(my_screen_mode_t mode)
{
    if (s_graphics_framebuffer != NULL) {
        return 0;  // Already allocated
    }

    int fb_size;
    if (mode == MY_SM_VGA13H) {
        fb_size = GFX_VGA_SIZE;
        s_gfx_width = GFX_VGA_WIDTH;
        s_gfx_height = GFX_VGA_HEIGHT;
        s_gfx_scale = GFX_VGA_SCALE;
        s_gfx_margin_x = GFX_VGA_MARGIN_X;
        s_gfx_margin_y = GFX_VGA_MARGIN_Y;
    } else {
        ESP_LOGE(TAG, "Unknown graphics mode for allocation: %d", mode);
        return -1;
    }

    // Try internal RAM first (faster for DMA)
    s_graphics_framebuffer = heap_caps_malloc(fb_size,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

#ifdef CONFIG_SPIRAM
    if (!s_graphics_framebuffer) {
        ESP_LOGW(TAG, "Internal RAM tight, using PSRAM for framebuffer");
        s_graphics_framebuffer = heap_caps_malloc(fb_size, MALLOC_CAP_SPIRAM);
    }
#endif

    if (!s_graphics_framebuffer) {
        ESP_LOGE(TAG, "Failed to allocate graphics framebuffer (%d bytes)", fb_size);
        return -1;
    }

    if (esp_ptr_internal(s_graphics_framebuffer)) {
        ESP_LOGI(TAG, "Framebuffer in INTERNAL RAM at %p (%d bytes)", s_graphics_framebuffer, fb_size);
    } else if (esp_ptr_external_ram(s_graphics_framebuffer)) {
        ESP_LOGW(TAG, "Framebuffer in PSRAM at %p (%d bytes)", s_graphics_framebuffer, fb_size);
    }

    memset(s_graphics_framebuffer, 0, fb_size);
    return 0;
}

static void free_graphics_framebuffer(void)
{
    if (s_graphics_framebuffer) {
        heap_caps_free(s_graphics_framebuffer);
        s_graphics_framebuffer = NULL;
        s_gfx_width = 0;
        s_gfx_height = 0;
        s_gfx_scale = 0;
        s_gfx_margin_x = 0;
        s_gfx_margin_y = 0;
        ESP_LOGI(TAG, "Freed graphics framebuffer");
    }
}

static void rebuild_attr_lut(void)
{
    const uint16_t *palette = vterm_get_palette();

    for (int attr = 0; attr < 256; attr++) {
        uint8_t fg_idx = VTERM_ATTR_FG(attr);
        uint8_t bg_idx = VTERM_ATTR_BG(attr);

        uint16_t fg_color = palette[fg_idx];
        uint16_t bg_color = palette[bg_idx];

        uint32_t bg32 = (bg_color << 16) | bg_color;
        uint32_t fg32 = (fg_color << 16) | fg_color;

        ATTR_LUT[attr][0] = bg32;
        ATTR_LUT[attr][1] = fg32 ^ bg32;  // xor32
    }
}

static void precompute_tables(void)
{
    // Build ATTR_LUT from vterm palette
    rebuild_attr_lut();

    // Pre-compute glyph byte to pixel masks
    for (int i = 0; i < 256; i++) {
        BYTE_MASKS[i][0] = MASK_LUT[(i >> 6) & 0x03];
        BYTE_MASKS[i][1] = MASK_LUT[(i >> 4) & 0x03];
        BYTE_MASKS[i][2] = MASK_LUT[(i >> 2) & 0x03];
        BYTE_MASKS[i][3] = MASK_LUT[i & 0x03];
    }
}

// Initialize backlight PWM for Sunton boards
static void backlight_init(void)
{
    // Configure LEDC timer
    ledc_timer_config_t timer_conf = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = BACKLIGHT_LEDC_TIMER,
        .freq_hz = 1000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer_conf));

    // Configure LEDC channel
    ledc_channel_config_t channel_conf = {
        .gpio_num = BACKLIGHT_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BACKLIGHT_LEDC_CH,
        .timer_sel = BACKLIGHT_LEDC_TIMER,
        .duty = 255,  // Full brightness (0-255)
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel_conf));

    ESP_LOGI(TAG, "Backlight initialized on GPIO %d", BACKLIGHT_GPIO);
}

// Set backlight brightness (0-255)
void my_display_set_brightness(uint8_t brightness)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, BACKLIGHT_LEDC_CH, brightness);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, BACKLIGHT_LEDC_CH);
}

static IRAM_ATTR bool on_bounce_empty(esp_lcd_panel_handle_t panel, void *buf,
                                    int pos_px, int len_bytes, void *user_ctx)
{
    // Clear to black - also serves as fallback if nothing is ready
    memset(buf, 0, len_bytes);

    int y_start = pos_px / SCREEN_WIDTH;
    int num_lines = (len_bytes / 2) / SCREEN_WIDTH;

    // Frame counter for cursor blink (increment at start of each frame)
    if (y_start == 0) s_frame_count++;

    // === GRAPHICS MODE (MY_SM_VGA13H) ===
    if (s_screen_mode == MY_SM_VGA13H && s_graphics_framebuffer) {
        uint16_t *dest_base = (uint16_t *)buf;
        int gfx_width = s_gfx_width;
        int gfx_height = s_gfx_height;
        int gfx_scale = s_gfx_scale;
        int gfx_margin_x = s_gfx_margin_x;
        int gfx_margin_y = s_gfx_margin_y;

        for (int line = 0; line < num_lines; line++) {
            int lcd_y = y_start + line;

            // Skip top/bottom margins
            if (lcd_y < gfx_margin_y || lcd_y >= gfx_margin_y + gfx_height * gfx_scale)
                continue;

            // Map LCD Y to source framebuffer Y (subtract margin, divide by scale)
            int src_y = (lcd_y - gfx_margin_y) / gfx_scale;
            if (src_y >= gfx_height) continue;

            uint16_t *dest = dest_base + (line * SCREEN_WIDTH);
            const uint8_t *src_row = &s_graphics_framebuffer[src_y * gfx_width];

            // Skip left margin (black from memset)
            dest += gfx_margin_x;

            // 2x horizontal scaling for VGA13H on 800x480 (320*2=640)
            for (int x = 0; x < gfx_width; x++) {
                uint16_t color = s_vga_palette[src_row[x]];
                *dest++ = color;
                *dest++ = color;
            }
            // Right margin already black from memset
        }
        return false;
    }

    // === TEXT MODE (MY_SM_TEXT) ===
    // Read from the render snapshot buffer (not the live vterm buffer)
    if (!s_render_buffer) return false;

    const vterm_cell_t *src_buf = s_render_buffer;

    // Cursor state: check once per callback
    int cursor_col = s_cursor_col;
    int cursor_row = s_cursor_row;
    // Blink at ~2Hz: frame_count >> 4 toggles every 16 frames (~0.5s at 30fps)
    int cursor_blink_on = (s_frame_count >> 4) & 1;

    for (int line = 0; line < num_lines; line++) {
        int y = y_start + line;
        int text_row = y / FONT_HEIGHT;
        if (text_row >= TEXT_ROWS) continue;

        int glyph_y = y % FONT_HEIGHT;
        uint32_t *dest = (uint32_t *)((uint8_t *)buf + (line * SCREEN_WIDTH * 2));

        // Check if cursor should be drawn on this scanline (last 2 rows of glyph)
        int draw_cursor = (cursor_row >= 0 && text_row == cursor_row &&
                          glyph_y >= FONT_HEIGHT - 2 && cursor_blink_on);

        // Get pointer to the start of the row in the cell buffer
        const vterm_cell_t *cell_row_ptr = &src_buf[text_row * TEXT_COLS];

        // Process 2 cells at a time using 32-bit aligned reads
        const uint32_t *cell_pairs = (const uint32_t *)cell_row_ptr;

        for (int pair = 0; pair < TEXT_COLS / 2; pair++) {
            uint32_t cell_data = cell_pairs[pair];

            // Extract cell 0 (low 16 bits): ch in bits 0-7, attr in bits 8-15
            uint8_t ch0 = cell_data & 0xFF;
            uint8_t attr0 = (cell_data >> 8) & 0xFF;

            // Extract cell 1 (high 16 bits): ch in bits 16-23, attr in bits 24-31
            uint8_t ch1 = (cell_data >> 16) & 0xFF;
            uint8_t attr1 = (cell_data >> 24) & 0xFF;

            // --- Render cell 0 ---
            uint32_t bg32_0 = ATTR_LUT[attr0][0];
            uint32_t xor32_0 = ATTR_LUT[attr0][1];
            uint8_t glyph0 = font_ram[ch0][glyph_y];

            if (glyph0 == 0) {
                *dest++ = bg32_0; *dest++ = bg32_0; *dest++ = bg32_0; *dest++ = bg32_0;
            } else {
                const uint32_t *m = BYTE_MASKS[glyph0];
                *dest++ = (xor32_0 & m[0]) ^ bg32_0;
                *dest++ = (xor32_0 & m[1]) ^ bg32_0;
                *dest++ = (xor32_0 & m[2]) ^ bg32_0;
                *dest++ = (xor32_0 & m[3]) ^ bg32_0;
            }

            // Cursor underscore for cell 0
            if (draw_cursor && pair * 2 == cursor_col) {
                uint32_t fg32 = bg32_0 ^ xor32_0;
                dest[-4] = fg32; dest[-3] = fg32; dest[-2] = fg32; dest[-1] = fg32;
            }

            // --- Render cell 1 ---
            uint32_t bg32_1 = ATTR_LUT[attr1][0];
            uint32_t xor32_1 = ATTR_LUT[attr1][1];
            uint8_t glyph1 = font_ram[ch1][glyph_y];

            if (glyph1 == 0) {
                *dest++ = bg32_1; *dest++ = bg32_1; *dest++ = bg32_1; *dest++ = bg32_1;
            } else {
                const uint32_t *m = BYTE_MASKS[glyph1];
                *dest++ = (xor32_1 & m[0]) ^ bg32_1;
                *dest++ = (xor32_1 & m[1]) ^ bg32_1;
                *dest++ = (xor32_1 & m[2]) ^ bg32_1;
                *dest++ = (xor32_1 & m[3]) ^ bg32_1;
            }

            // Cursor underscore for cell 1
            if (draw_cursor && pair * 2 + 1 == cursor_col) {
                uint32_t fg32 = bg32_1 ^ xor32_1;
                dest[-4] = fg32; dest[-3] = fg32; dest[-2] = fg32; dest[-1] = fg32;
            }
        }
    }
    return false;
}

static IRAM_ATTR bool on_vsync(esp_lcd_panel_handle_t panel,
                                const esp_lcd_rgb_panel_event_data_t *edata,
                                void *user_ctx)
{
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    if (s_waiting_for_vsync && s_vsync_sem) {
        xSemaphoreGiveFromISR(s_vsync_sem, &xHigherPriorityTaskWoken);
        s_waiting_for_vsync = false;
    }
    return xHigherPriorityTaskWoken;
}

void my_display_init(void)
{
    ESP_LOGI(TAG, "Initializing RGB LCD for %s", BOARD_NAME);

    volatile const void *exports[] = { // for ELF binaries
        (void *)my_display_refresh_palette,
        (void *)my_display_set_brightness,
        (void *)my_display_set_mode,
        (void *)my_display_get_mode,
        (void *)my_display_get_framebuffer,
        (void *)my_display_get_fb_width,
        (void *)my_display_get_fb_height,
        (void *)my_display_set_vga_palette,
        (void *)my_display_set_vga_palette_entry,
        (void *)my_display_get_vga_palette_entry,
        (void *)my_display_wait_vsync,
        (void *)my_gfx_clear,
        (void *)my_gfx_pixel,
        (void *)my_gfx_hline,
        (void *)my_gfx_vline,
        (void *)my_gfx_rect,
        (void *)my_gfx_rectfill,
    };
    (void)exports; // suppress unused warning

    // Allocate render snapshot buffer in internal RAM (for fast ISR reads)
    size_t buf_size = TEXT_ROWS * TEXT_COLS * sizeof(vterm_cell_t);
    s_render_buffer = (vterm_cell_t *)heap_caps_malloc(buf_size,
                        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_render_buffer) {
        ESP_LOGE(TAG, "Failed to allocate render buffer (%d bytes)", (int)buf_size);
    } else {
        // Clear to spaces with default attribute
        uint16_t fill = (VTERM_DEFAULT_ATTR << 8) | ' ';
        uint32_t fill32 = (fill << 16) | fill;
        uint32_t *p = (uint32_t *)s_render_buffer;
        for (size_t i = 0; i < buf_size / 4; i++) {
            p[i] = fill32;
        }
        ESP_LOGI(TAG, "Render snapshot buffer allocated (%d bytes)", (int)buf_size);
    }
    
    // Initialize backlight first (so display is visible during init)
    backlight_init();
    
    // Initialize VGA palette and precompute tables
    init_vga_palette();
    precompute_tables();

    // Load font to RAM
    memset(font_ram, 0, sizeof(font_ram));
    for (int i = 0x20; i < 0x100; i++)
        memcpy(font_ram[i], &terminus16_glyph_bitmap[(i - 0x20) * 16], 16);

    // Create vsync semaphore for graphics mode synchronization
    s_vsync_sem = xSemaphoreCreateBinary();

    // RGB panel configuration (board-specific via defines)
    esp_lcd_rgb_panel_config_t panel_config = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = PCLK_HZ,
            .h_res = SCREEN_WIDTH,
            .v_res = SCREEN_HEIGHT,
            .hsync_pulse_width = HSYNC_PULSE_WIDTH,
            .hsync_back_porch = HSYNC_BACK_PORCH,
            .hsync_front_porch = HSYNC_FRONT_PORCH,
            .vsync_pulse_width = VSYNC_PULSE_WIDTH,
            .vsync_back_porch = VSYNC_BACK_PORCH,
            .vsync_front_porch = VSYNC_FRONT_PORCH,
            .flags.pclk_active_neg = PCLK_ACTIVE_NEG,
#if defined(BOARD_ESP32_8048S043C)
            .flags.pclk_idle_high = PCLK_IDLE_HIGH,
            .flags.hsync_idle_low = HSYNC_IDLE_LOW,
            .flags.vsync_idle_low = VSYNC_IDLE_LOW,
#endif
        },
        .data_width = 16,
        .bits_per_pixel = 16,
        .num_fbs = 0,
        .flags.no_fb = 1,
        .bounce_buffer_size_px = SCREEN_WIDTH * BOUNCE_HEIGHT_PX,
        .hsync_gpio_num = HSYNC_GPIO,
        .vsync_gpio_num = VSYNC_GPIO,
        .de_gpio_num = DE_GPIO,
        .pclk_gpio_num = PCLK_GPIO,
        .disp_gpio_num = -1,
        // Data pins: RGB565 (16 pins) - order depends on board
        .data_gpio_nums = {
#if defined(BOARD_ESP32_8048S043C)
            // ESP32-8048S043C needs R,G,B order (opposite of 7" panel)
            DATA_GPIO_R0, DATA_GPIO_R1, DATA_GPIO_R2, DATA_GPIO_R3, DATA_GPIO_R4,
            DATA_GPIO_G0, DATA_GPIO_G1, DATA_GPIO_G2, DATA_GPIO_G3, DATA_GPIO_G4, DATA_GPIO_G5,
            DATA_GPIO_B0, DATA_GPIO_B1, DATA_GPIO_B2, DATA_GPIO_B3, DATA_GPIO_B4
#else
            // ESP32-8048S070C uses B,G,R order
            DATA_GPIO_B0, DATA_GPIO_B1, DATA_GPIO_B2, DATA_GPIO_B3, DATA_GPIO_B4,
            DATA_GPIO_G0, DATA_GPIO_G1, DATA_GPIO_G2, DATA_GPIO_G3, DATA_GPIO_G4, DATA_GPIO_G5,
            DATA_GPIO_R0, DATA_GPIO_R1, DATA_GPIO_R2, DATA_GPIO_R3, DATA_GPIO_R4
#endif
        },
    };

    // DIAGNOSTIC: Log the pin configuration for debugging
    ESP_LOGI(TAG, "=== RGB Panel Pin Configuration ===");
    ESP_LOGI(TAG, "Board: %s", BOARD_NAME);
    ESP_LOGI(TAG, "Red pins:   R0=%d R1=%d R2=%d R3=%d R4=%d",
             DATA_GPIO_R0, DATA_GPIO_R1, DATA_GPIO_R2, DATA_GPIO_R3, DATA_GPIO_R4);
    ESP_LOGI(TAG, "Green pins: G0=%d G1=%d G2=%d G3=%d G4=%d G5=%d",
             DATA_GPIO_G0, DATA_GPIO_G1, DATA_GPIO_G2, DATA_GPIO_G3, DATA_GPIO_G4, DATA_GPIO_G5);
    ESP_LOGI(TAG, "Blue pins:  B0=%d B1=%d B2=%d B3=%d B4=%d",
             DATA_GPIO_B0, DATA_GPIO_B1, DATA_GPIO_B2, DATA_GPIO_B3, DATA_GPIO_B4);
#if defined(BOARD_ESP32_8048S043C)
    ESP_LOGI(TAG, "Array order: R[0-4], G[0-5], B[0-4] (4.3\" panel)");
#else
    ESP_LOGI(TAG, "Array order: B[0-4], G[0-5], R[0-4] (7\" panel)");
#endif
    ESP_LOGI(TAG, "===================================");

    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&panel_config, &panel_handle));

    esp_lcd_rgb_panel_event_callbacks_t cbs = {
        .on_bounce_empty = on_bounce_empty,
        .on_vsync = on_vsync,
    };
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(panel_handle, &cbs, NULL));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));

    ESP_LOGI(TAG, "Display ready: %dx%d pixels, %dx%d chars",
            SCREEN_WIDTH, SCREEN_HEIGHT, TEXT_COLS, TEXT_ROWS);
}

void my_display_set_buffer(vterm_cell_t *cells)
{
    s_display_buffer = cells;
    // Do initial snapshot so display has content immediately
    if (cells && s_render_buffer) {
        memcpy(s_render_buffer, cells, TEXT_ROWS * TEXT_COLS * sizeof(vterm_cell_t));
    }
}

// Snapshot the live vterm buffer into the render buffer.
// Called by the console layer after each write() completes.
void my_display_snapshot(void)
{
    if (s_display_buffer && s_render_buffer) {
        memcpy(s_render_buffer, s_display_buffer,
               TEXT_ROWS * TEXT_COLS * sizeof(vterm_cell_t));
    }
}

// Rebuild ATTR_LUT when palette changes (call after vterm_set_palette*)
void my_display_refresh_palette(void)
{
    rebuild_attr_lut();
}

// Set cursor position for blinking underscore (-1 to hide)
void my_display_set_cursor(int col, int row)
{
    s_cursor_col = col;
    s_cursor_row = row;
}

void my_display_set_callbacks(const my_display_callbacks_t *cb)
{
    s_callbacks = cb;
}

// ============================================================================
// Screen Mode API
// ============================================================================

my_screen_mode_t my_display_get_mode(void)
{
    return s_screen_mode;
}

int my_display_set_mode(my_screen_mode_t mode)
{
    if (mode == s_screen_mode) {
        return 0;  // Already in this mode
    }

    if (mode == MY_SM_VGA13H) {
        // Notify console to save text state and redirect output
        if (s_callbacks && s_callbacks->enter_graphics) {
            if (s_callbacks->enter_graphics() != 0) return -1;
        }

        // Switch to graphics mode
        if (allocate_graphics_framebuffer(mode) != 0) {
            // Rollback
            if (s_callbacks && s_callbacks->exit_graphics)
                s_callbacks->exit_graphics();
            return -1;
        }
        s_screen_mode = mode;
        s_display_buffer = NULL;  // Disable text buffer pointer
        ESP_LOGI(TAG, "Switched to VGA13H mode (320x200, 2x upscale to 640x400 centered on 800x480)");
    }
    else if (mode == MY_SM_TEXT) {
        // Switch back to text mode
        s_screen_mode = MY_SM_TEXT;
        free_graphics_framebuffer();

        // Notify console to restore text state and routing
        if (s_callbacks && s_callbacks->exit_graphics)
            s_callbacks->exit_graphics();

        // Re-link display buffer from vterm
        if (s_callbacks && s_callbacks->get_text_buffer)
            s_display_buffer = s_callbacks->get_text_buffer();

        // Flush stale input accumulated during graphics mode
        if (s_callbacks && s_callbacks->flush_input)
            s_callbacks->flush_input();

        ESP_LOGI(TAG, "Switched to text mode");
    }
    else {
        ESP_LOGE(TAG, "Unknown screen mode: %d", mode);
        return -1;
    }

    return 0;
}

uint8_t *my_display_get_framebuffer(void)
{
    return s_graphics_framebuffer;
}

int my_display_get_fb_width(void)
{
    return s_gfx_width;
}

int my_display_get_fb_height(void)
{
    return s_gfx_height;
}

// ============================================================================
// VGA Palette API
// ============================================================================

void my_display_set_vga_palette(const uint16_t palette[256])
{
    memcpy(s_vga_palette, palette, sizeof(s_vga_palette));
}

void my_display_set_vga_palette_entry(int index, uint16_t rgb565)
{
    if (index >= 0 && index < 256) {
        s_vga_palette[index] = rgb565;
    }
}

uint16_t my_display_get_vga_palette_entry(int index)
{
    if (index >= 0 && index < 256) {
        return s_vga_palette[index];
    }
    return 0;
}

// ============================================================================
// VSYNC Synchronization
// ============================================================================

void my_display_wait_vsync(void)
{
    if (s_screen_mode != MY_SM_VGA13H || !s_vsync_sem) return;
    s_waiting_for_vsync = true;
    xSemaphoreTake(s_vsync_sem, pdMS_TO_TICKS(100));  // Timeout ~2 frames
}

// ============================================================================
// Graphics Primitives
// ============================================================================

void my_gfx_clear(uint8_t color)
{
    if (!s_graphics_framebuffer || s_gfx_width == 0) return;
    memset(s_graphics_framebuffer, color, s_gfx_width * s_gfx_height);
}

void my_gfx_pixel(int x, int y, uint8_t color)
{
    if (!s_graphics_framebuffer) return;
    if (x < 0 || x >= s_gfx_width || y < 0 || y >= s_gfx_height) return;
    s_graphics_framebuffer[y * s_gfx_width + x] = color;
}

void my_gfx_hline(int x, int y, int len, uint8_t color)
{
    if (!s_graphics_framebuffer) return;
    if (y < 0 || y >= s_gfx_height) return;
    if (x < 0) { len += x; x = 0; }
    if (x + len > s_gfx_width) len = s_gfx_width - x;
    if (len <= 0) return;
    memset(&s_graphics_framebuffer[y * s_gfx_width + x], color, len);
}

void my_gfx_vline(int x, int y, int len, uint8_t color)
{
    if (!s_graphics_framebuffer) return;
    if (x < 0 || x >= s_gfx_width) return;
    if (y < 0) { len += y; y = 0; }
    if (y + len > s_gfx_height) len = s_gfx_height - y;
    if (len <= 0) return;
    uint8_t *p = &s_graphics_framebuffer[y * s_gfx_width + x];
    for (int i = 0; i < len; i++) {
        *p = color;
        p += s_gfx_width;
    }
}

void my_gfx_rect(int x, int y, int rw, int rh, uint8_t color)
{
    if (rw <= 0 || rh <= 0) return;
    // Top and bottom edges
    my_gfx_hline(x, y, rw, color);
    my_gfx_hline(x, y + rh - 1, rw, color);
    // Left and right edges (skip corners already drawn)
    if (rh > 2) {
        my_gfx_vline(x, y + 1, rh - 2, color);
        my_gfx_vline(x + rw - 1, y + 1, rh - 2, color);
    }
}

void my_gfx_rectfill(int x, int y, int rw, int rh, uint8_t color)
{
    if (!s_graphics_framebuffer) return;
    // Clip
    if (x < 0) { rw += x; x = 0; }
    if (y < 0) { rh += y; y = 0; }
    if (x + rw > s_gfx_width) rw = s_gfx_width - x;
    if (y + rh > s_gfx_height) rh = s_gfx_height - y;
    if (rw <= 0 || rh <= 0) return;

    uint8_t *p = &s_graphics_framebuffer[y * s_gfx_width + x];
    for (int row = 0; row < rh; row++) {
        memset(p, color, rw);
        p += s_gfx_width;
    }
}
