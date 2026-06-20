#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_console.h"
#include "nvs_flash.h"
#include "host/ble_store.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"

#include "breezybox.h"
#include "rgb_display.h"
#include "my_console_io.h"
#include "bt_keyboard.h"
#include "vterm.h"

// microSD card (SD-SPI mode) - Sunton ESP32-8048S070C pinout
#define SD_MOUNT_POINT  "/sdcard"
#define SD_PIN_MOSI     11
#define SD_PIN_MISO     13
#define SD_PIN_CLK      12
#define SD_PIN_CS       10

// Board-specific serial interface includes
// Both Sunton boards (ESP32-8048S070C and ESP32-8048S043C) expose only a
// CH340 USB-to-Serial chip wired to UART0 over their USB-C port; they do NOT
// expose the ESP32-S3 native USB. So UART0 is the default console.
// Define BOARD_USE_USB_JTAG to use the native USB-Serial-JTAG instead.
#if defined(BOARD_USE_USB_JTAG)
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#else
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#define SERIAL_UART_NUM UART_NUM_0
#define SERIAL_TX_PIN   43
#define SERIAL_RX_PIN   44
#define SERIAL_BAUD     115200
#endif

static const char *TAG = "main";

// Compatibility alias for ELF apps (e.g. plasma) built against the old
// my_display API. Forwards to the current rgb_display component.
void my_display_refresh_palette(void)
{
    rgb_display_refresh_palette();
}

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
    rgb_display_set_brightness((uint8_t)val);
    printf("Brightness set to %d\n", val);
    return 0;
}

// Mount the microSD card (SD-SPI) at /sdcard. Best-effort: logs a warning if
// no card is present so boot continues normally.
static void sdcard_init(void)
{
    esp_err_t ret;

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = SD_PIN_MOSI,
        .miso_io_num = SD_PIN_MISO,
        .sclk_io_num = SD_PIN_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4000,
    };
    ret = spi_bus_initialize(SPI2_HOST, &bus_cfg, SDSPI_DEFAULT_DMA);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "SD: failed to init SPI bus (%s)", esp_err_to_name(ret));
        return;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;

    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = SD_PIN_CS;
    slot_config.host_id = SPI2_HOST;

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };

    sdmmc_card_t *card = NULL;
    ret = esp_vfs_fat_sdspi_mount(SD_MOUNT_POINT, &host, &slot_config,
                                  &mount_config, &card);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "SD: no card mounted at %s (%s)",
                 SD_MOUNT_POINT, esp_err_to_name(ret));
        return;
    }
    ESP_LOGI(TAG, "SD card mounted at %s", SD_MOUNT_POINT);
    sdmmc_card_print_info(stdout, card);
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
#if defined(BOARD_USE_USB_JTAG)
    // Native USB Serial JTAG (only if the board exposes the S3 native USB)
    usb_serial_jtag_driver_config_t usb_config = {
        .tx_buffer_size = 256,
        .rx_buffer_size = 256,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_config));
    usb_serial_jtag_vfs_use_driver();
#else
    // Default: UART0 connected to the CH340 USB-to-Serial chip (both Sunton boards)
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

    // Mount microSD card if present (best-effort)
    sdcard_init();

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