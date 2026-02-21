#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_console.h"
#include "nvs_flash.h"
#include "host/ble_store.h"

#include "breezybox.h"
#include "rgb_display.h"
#include "my_console_io.h"
#include "bt_keyboard.h"
#include "vterm.h"

// Board-specific serial interface includes
#if defined(BOARD_ESP32_8048S043C)
// ESP32-8048S043C uses CH340 USB-to-Serial chip connected to UART0
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#define SERIAL_UART_NUM UART_NUM_0
#define SERIAL_TX_PIN   43
#define SERIAL_RX_PIN   44
#define SERIAL_BAUD     115200
#else
// ESP32-8048S070C uses native USB Serial JTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif

static const char *TAG = "main";

// BreezyBox command to scan for BT
int cmd_btscan(int argc, char **argv) {
    int verbose = (argc > 1 && strcmp(argv[1], "-v") == 0);
    return bt_keyboard_scan_ex(verbose) == ESP_OK ? 0 : 1;
}

// Command Wrapper
int cmd_btconnect(int argc, char **argv) {
    return bt_keyboard_connect_native() == ESP_OK ? 0 : 1;
}

static int cmd_btclear(int argc, char **argv) {
    bt_keyboard_clear_bonds();
    printf("Bonds cleared. Restart device.\n");
    return 0;
}

// BreezyBox command to check BT status
static int cmd_btstatus(int argc, char **argv)
{
    if (bt_keyboard_connected()) {
        printf("BT keyboard: connected\n");
    } else {
        printf("BT keyboard: not connected\n");
        printf("Use 'btscan' to search for keyboards\n");
    }
    return 0;
}

// DEBUG
static int cmd_vt(int argc, char **argv)
{
    if (argc < 2) {
        printf("Active: VT%d\n", vterm_get_active());
        return 0;
    }
    int n = atoi(argv[1]);
    if (n >= 0 && n < VTERM_COUNT) {
        vterm_switch(n);
        printf("Switched to VT%d\n", n);
    }
    return 0;
}

// DEBUG
static int cmd_keytest(int argc, char **argv)
{
    printf("Press keys (Ctrl+C to exit):\n");
    while (1) {
        int c = getchar();
        if (c == 3) break;  // Ctrl+C
        if (c == EOF) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (c >= 32 && c < 127) {
            printf("0x%02X '%c'\n", c, c);
        } else {
            printf("0x%02X\n", c);
        }
    }
    return 0;
}

// DEBUG
static int cmd_colortest(int argc, char **argv)
{
    printf("\033[31mRed\033[0m ");
    printf("\033[32mGreen\033[0m ");
    printf("\033[33mYellow\033[0m ");
    printf("\033[34mBlue\033[0m ");
    printf("\033[1;35mBright Magenta\033[0m\n");
    printf("\033[41;37mWhite on Red\033[0m\n");
    return 0;
}

// Set console output routing (lcd, usb, or both)
static int cmd_setcon(int argc, char **argv)
{
    if (argc < 2) {
        console_output_mode_t mode = my_console_get_output_mode();
        const char *mode_str = (mode == CONSOLE_OUT_LCD) ? "lcd" :
                                (mode == CONSOLE_OUT_USB) ? "usb" : "both";
        int usb_connected = my_console_usb_connected();
        printf("Console output: %s\n", mode_str);
        printf("USB status: %s\n", usb_connected ? "connected" : "disconnected (auto-skipped)");
        printf("Usage: setcon <lcd|usb|both|usbreset>\n");
        return 0;
    }

    const char *arg = argv[1];

    // Handle USB reset command
    if (strcmp(arg, "usbreset") == 0) {
        my_console_usb_reconnect();
        printf("USB detection reset - will re-probe on next write\n");
        return 0;
    }

    console_output_mode_t mode;

    if (strcmp(arg, "lcd") == 0) {
        mode = CONSOLE_OUT_LCD;
    } else if (strcmp(arg, "usb") == 0) {
        mode = CONSOLE_OUT_USB;
    } else if (strcmp(arg, "both") == 0) {
        mode = CONSOLE_OUT_BOTH;
    } else {
        printf("Invalid mode: %s\n", arg);
        printf("Usage: setcon <lcd|usb|both|usbreset>\n");
        return 1;
    }

    my_console_set_output_mode(mode);
    printf("Console output: %s\n", arg);
    return 0;
}

// Set display backlight brightness (0-255)
static int cmd_brightness(int argc, char **argv)
{
    if (argc < 2) {
        printf("Usage: brightness <0-255>\n");
        printf("  0 = off, 255 = full brightness\n");
        return 0;
    }
    int val = atoi(argv[1]);
    if (val < 0) val = 0;
    if (val > 255) val = 255;
    my_display_set_brightness((uint8_t)val);
    printf("Brightness set to %d\n", val);
    return 0;
}

// Main loop - keeps task alive while DMA renders display
static void main_loop(void)
{
    // Display renders via DMA bounce-buffer callbacks (zero-copy from vterm)
    // This loop just keeps the main task alive
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main(void)
{
    // Initialize board-specific serial interface
#if defined(BOARD_ESP32_8048S043C)
    // ESP32-8048S043C: Use UART0 connected to CH340 USB-to-Serial chip
    uart_config_t uart_config = {
        .baud_rate = SERIAL_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(SERIAL_UART_NUM, 256, 256, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(SERIAL_UART_NUM, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(SERIAL_UART_NUM, SERIAL_TX_PIN, SERIAL_RX_PIN,
                                  UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    // Use UART for VFS (stdin/stdout)
    uart_vfs_dev_use_driver(SERIAL_UART_NUM);
#else
    // ESP32-8048S070C: Use native USB Serial JTAG
    usb_serial_jtag_driver_config_t usb_config = {
        .tx_buffer_size = 256,
        .rx_buffer_size = 256,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_config));
    usb_serial_jtag_vfs_use_driver();
#endif

    printf("\n--- Boot sequence complete. Starting ESP32-DOS ---\n");

    printf("Initializing display...\n");
    rgb_display_init();
    printf("Display initialized\n");

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    // Initialize VTerm & Console (also links vterm buffer to display)
    if (my_console_init() != ESP_OK) {
        ESP_LOGE(TAG, "Console init failed!");
        return;
    }

    bt_keyboard_set_char_callback(my_console_bt_receive);
    if (bt_keyboard_init() == ESP_OK) {
        // BT initialized successfully
    } else {
        ESP_LOGW(TAG, "BT init failed, USB-only mode");
    }

    breezybox_start_stdio(8192, 5);

    // Register custom commands
    extern int cmd_testgfx(int argc, char **argv);
    static const esp_console_cmd_t cmds[] = {
        { .command = "btscan", .help = "Scan for BT keyboards", .hint = "[-v]", .func = &cmd_btscan },
        { .command = "btconnect", .help = "Connect to found HID", .func = &cmd_btconnect },
        { .command = "btclear", .help = "Clear saved BT devices", .func = &cmd_btclear },
        { .command = "btstatus", .help = "Show BT keyboard status", .func = &cmd_btstatus },
        { .command = "vt", .help = "Switch VT", .func = &cmd_vt },
        { .command = "keytest", .help = "Keys test", .func = &cmd_keytest },
        { .command = "colortest", .help = "ANSI colors test", .func = &cmd_colortest },
        { .command = "setcon", .help = "Set console output", .hint = "<lcd|usb|both>", .func = &cmd_setcon },
        { .command = "brightness", .help = "Set backlight", .hint = "<0-255>", .func = &cmd_brightness },
        { .command = "testgfx", .help = "VGA graphics demo", .hint = "[-t seconds] [-v]", .func = &cmd_testgfx },
    };
    for (int i = 0; i < sizeof(cmds)/sizeof(cmds[0]); i++) {
        esp_console_cmd_register(&cmds[i]);
    }

    // Keep main task alive (display renders via DMA callbacks)
    main_loop();
}