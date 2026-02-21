/*
 * my_console_io.c - Custom VFS console with VTerm integration
 *
 * Redirects stdin/stdout to virtual terminals, supporting multiple
 * VTs with hotkey switching (F1-F4, Ctrl+F1-F4).
 *
 * Supports multiple boards:
 *   - ESP32-8048S070C: Uses native USB Serial JTAG
 *   - ESP32-8048S043C: Uses UART0 connected to CH340 USB-to-Serial chip
 */

#include "my_console_io.h"
#include "rgb_display.h"
#include "vterm.h"
#include "esp_vfs.h"
#include "esp_vfs_dev.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// Board-specific serial interface
#if defined(BOARD_ESP32_8048S043C)
// ESP32-8048S043C uses CH340 USB-to-Serial chip connected to UART0
#include "driver/uart.h"
#define SERIAL_UART_NUM UART_NUM_0

// Try without CRLF conversion - modern terminals should handle LF-only
#define serial_write_bytes(data, len, timeout) uart_write_bytes(SERIAL_UART_NUM, data, len)
#define serial_read_bytes(data, len, timeout)  uart_read_bytes(SERIAL_UART_NUM, data, len, timeout)
#else
// ESP32-8048S070C uses native USB Serial JTAG
#include "driver/usb_serial_jtag.h"
#define serial_write_bytes(data, len, timeout) usb_serial_jtag_write_bytes(data, len, timeout)
#define serial_read_bytes(data, len, timeout)  usb_serial_jtag_read_bytes(data, len, timeout)
#endif

#define CONSOLE_DEV_PATH "/dev/breezy"

// Track O_NONBLOCK flag per local fd
// We support up to 4 open fds (stdin, stdout, and their stdio duplicates)
#define MAX_CONSOLE_FDS 4
static int s_fd_flags[MAX_CONSOLE_FDS] = {0};
static int s_next_local_fd = 0;

// Console output routing mode
static console_output_mode_t s_output_mode = CONSOLE_OUT_BOTH;
static console_output_mode_t s_saved_output_mode = CONSOLE_OUT_BOTH;

// USB connectivity state
static int s_usb_connected = 1;  // Assume connected until proven otherwise
static int s_usb_fail_count = 0;
#define USB_FAIL_THRESHOLD 3     // Switch to LCD-only after this many consecutive failures

void my_console_bt_receive(char c)
{
    vterm_input_feed(c);
}

int my_console_bt_active(void)
{
    return 0;
}

// ============ VFS Implementation ============

// Check if data contains terminal probe sequences that shouldn't go to USB
// Returns true if the data should NOT be sent to USB serial
// (These are queries/probes that vterm handles internally)
static int is_terminal_probe(const char *data, size_t size)
{
    if (size < 4) return 0;
    
    for (size_t i = 0; i + 3 < size; i++) {
        if (data[i] == '\x1b' && data[i+1] == '[') {
            // ESC[5n - Device status query
            // ESC[6n - Cursor position query
            if ((data[i+2] == '5' || data[i+2] == '6') && data[i+3] == 'n') {
                return 1;
            }
            // ESC[999C - Move cursor to far right (used by getColumns probe)
            if (i + 5 <= size && 
                data[i+2] == '9' && data[i+3] == '9' && data[i+4] == '9' && data[i+5] == 'C') {
                return 1;
            }
        }
    }
    
    // Also check exact 4-byte queries
    if (size == 4 && data[0] == '\x1b' && data[1] == '[' &&
        (data[2] == '5' || data[2] == '6') && data[3] == 'n') {
        return 1;
    }
    
    return 0;
}

static ssize_t my_console_write(int fd, const void *data, size_t size)
{
    const char *str = (const char *)data;

    // In graphics mode, skip vterm entirely - output goes to USB only
    if (s_output_mode == CONSOLE_OUT_GFX) {
        if (s_usb_connected) {
            usb_serial_jtag_write_bytes(data, size, pdMS_TO_TICKS(1));
        }
        return size;
    }

    // Write to LCD (via VTerm) if enabled
    if (s_output_mode == CONSOLE_OUT_BOTH || s_output_mode == CONSOLE_OUT_LCD) {
        int active = vterm_get_active();
        
        // Write to vterm with LF->CRLF conversion
        // Send CR and LF together for proper handling
        for (size_t i = 0; i < size; i++) {
            if (str[i] == '\n') {
                vterm_write(active, "\r\n", 2);
            } else {
                vterm_write(active, &str[i], 1);
            }
        }

        // Sync cursor position for display
        int col, row, visible;
        vterm_get_cursor(active, &col, &row, &visible);
        my_display_set_cursor(visible ? col : -1, row);

        // Snapshot the vterm buffer for the display to render.
        // This ensures the display always sees a complete, consistent frame
        // rather than a partially-updated buffer (which causes flickering).
        my_display_snapshot();
        rgb_display_set_cursor(visible ? col : -1, row);
    }

    // Write to Serial if enabled and connected
    if ((s_output_mode == CONSOLE_OUT_BOTH || s_output_mode == CONSOLE_OUT_USB) && s_usb_connected) {
        // Skip device status queries to avoid duplicate responses from remote terminal
        if (!is_terminal_probe(str, size)) {
            // Serial terminals expect CRLF for newlines
            // Write with LF->CRLF conversion
            int total_written = 0;
            for (size_t i = 0; i < size; i++) {
                if (str[i] == '\n') {
                    // Send CR before LF
                    char cr = '\r';
                    int w = serial_write_bytes(&cr, 1, pdMS_TO_TICKS(1));
                    if (w < 1) {
                        s_usb_fail_count++;
                        if (s_usb_fail_count >= USB_FAIL_THRESHOLD && s_output_mode == CONSOLE_OUT_BOTH) {
                            s_usb_connected = 0;
                        }
                        break;
                    }
                    total_written += w;
                }
                int w = serial_write_bytes(&str[i], 1, pdMS_TO_TICKS(1));
                if (w < 1) {
                    s_usb_fail_count++;
                    if (s_usb_fail_count >= USB_FAIL_THRESHOLD && s_output_mode == CONSOLE_OUT_BOTH) {
                        s_usb_connected = 0;
                    }
                    break;
                }
                total_written += w;
            }
            
            if (total_written > 0) {
                s_usb_fail_count = 0;
                if (!s_usb_connected) {
                    s_usb_connected = 1;
                }
            }
        }
    }

    return size;
}

static ssize_t my_console_read(int fd, void *data, size_t size)
{
    char *buf = (char *)data;
    size_t count = 0;
    int idx = (fd >= 0 && fd < MAX_CONSOLE_FDS) ? fd : 0;
    int nonblock = (s_fd_flags[idx] & O_NONBLOCK);

    while (count < size) {
        // Drain serial bytes into vterm input queue
        char c;
        while (serial_read_bytes(&c, 1, 0) > 0) {
            // Convert CR to LF - terminals send \r, linenoise expects \n
            if (c == '\r') c = '\n';
            vterm_input_feed(c);
        }
        
        int active = vterm_get_active();
        // First char: wait with timeout. Subsequent chars: no wait (fill buffer if available)
        int timeout = (count == 0) ? (nonblock ? 0 : 50) : 0;
        int ch = vterm_getchar(active, timeout);
        
        if (ch >= 0) {
            // Convert CR to LF on output too (in case BT keyboard sends \r)
            if (ch == '\r') ch = '\n';
            
            buf[count++] = (char)ch;
            
            // Only break early on newline (end of line input)
            // Otherwise keep reading to fill buffer (needed for escape sequences)
            if (ch == '\n') {
                break;
            }
        } else {
            // No data available
            if (count > 0) {
                // Already have some data, return it
                break;
            }
            if (nonblock) {
                errno = EAGAIN;
                return -1;
            }
            // Blocking mode with no data yet - small delay and retry
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }

    return count;
}

static int my_console_open(const char *path, int flags, int mode)
{
    // Return unique local fd for each open
    int fd = s_next_local_fd;
    s_next_local_fd = (s_next_local_fd + 1) % MAX_CONSOLE_FDS;

    // Initialize flags (store O_RDONLY/O_WRONLY/O_RDWR info)
    if (fd < MAX_CONSOLE_FDS) {
        s_fd_flags[fd] = flags & O_NONBLOCK;  // Only track O_NONBLOCK
    }

    return fd;
}

static int my_console_close(int fd)
{
    return 0;
}

static int my_console_fstat(int fd, struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFCHR;  // Character device - makes isatty() return true
    return 0;
}

static int my_console_fsync(int fd)
{
    // No buffering, nothing to sync
    return 0;
}

#if CONFIG_VFS_SUPPORT_TERMIOS
static int my_console_tcsetattr(int fd, int optional_actions, const struct termios *p)
{
    // Accept any termios settings - we're already in raw-like mode
    return 0;
}

static int my_console_tcgetattr(int fd, struct termios *p)
{
    memset(p, 0, sizeof(*p));
    // Report as a basic terminal
    p->c_cflag = CS8;      // 8-bit chars
    p->c_cc[VMIN] = 1;     // Read returns after 1 char
    p->c_cc[VTIME] = 0;    // No timeout
    return 0;
}
#endif

static int my_console_fcntl(int fd, int cmd, int arg)
{
    // Use local fd to index flags array
    // Clamp fd to valid range
    int idx = (fd >= 0 && fd < MAX_CONSOLE_FDS) ? fd : 0;

    switch (cmd) {
    case F_GETFL:
        return s_fd_flags[idx];
    case F_SETFL:
        s_fd_flags[idx] = arg & O_NONBLOCK;  // Only track O_NONBLOCK
        return 0;
    default:
        return 0;
    }
}

// Callback when VT is switched
static void on_vt_switch(int new_vt)
{
    char msg[32];
    snprintf(msg, sizeof(msg), "\r\n[Switched to VT%d]\r\n", new_vt);
    serial_write_bytes(msg, strlen(msg), pdMS_TO_TICKS(10));

    // Sync cursor for new VT
    int col, row, visible;
    vterm_get_cursor(new_vt, &col, &row, &visible);
    rgb_display_set_cursor(visible ? col : -1, row);
}

// Custom log handler - always writes to serial, bypassing console VFS
static int serial_log_vprintf(const char *fmt, va_list args)
{
    char buf[256];
    int len = vsnprintf(buf, sizeof(buf), fmt, args);
    if (len > 0) {
        // Write with LF->CRLF conversion for proper terminal display
        for (int i = 0; i < len; i++) {
            if (buf[i] == '\n') {
                char cr = '\r';
                serial_write_bytes(&cr, 1, pdMS_TO_TICKS(10));
            }
            serial_write_bytes(&buf[i], 1, pdMS_TO_TICKS(10));
        }
    }
    return len;
}

// Probe serial connectivity by attempting a small write
static void probe_serial_connection(void)
{
#if defined(BOARD_ESP32_8048S043C)
    // UART is always "connected" - CH340 chip handles USB
    s_usb_connected = 1;
    s_usb_fail_count = 0;
#else
    // USB Serial JTAG: Try to write a single byte with very short timeout
    // If it fails, USB is likely not connected
    char probe = '\0';  // Null byte won't affect anything
    int written = serial_write_bytes(&probe, 1, pdMS_TO_TICKS(5));

    if (written <= 0) {
        s_usb_connected = 0;
        s_usb_fail_count = USB_FAIL_THRESHOLD;
    } else {
        s_usb_connected = 1;
        s_usb_fail_count = 0;
    }
#endif
}

// --- Display component callbacks ---
// These bridge the display component back to vterm + console I/O
static void my_console_enter_graphics_mode_internal(void)
{
    s_saved_output_mode = s_output_mode;
    s_output_mode = CONSOLE_OUT_GFX;
}

static void my_console_exit_graphics_mode_internal(void)
{
    s_output_mode = s_saved_output_mode;

    int col, row, visible;
    vterm_get_cursor(vterm_get_active(), &col, &row, &visible);
    rgb_display_set_cursor(visible ? col : -1, row);
}

static const uint16_t *display_cb_get_text_palette(void)
{
    return vterm_get_palette();
}

static int display_cb_enter_graphics(void)
{
    vterm_enter_graphics_mode();
    my_console_enter_graphics_mode_internal();
    return 0;
}

static int display_cb_exit_graphics(void)
{
    vterm_exit_graphics_mode();
    my_console_exit_graphics_mode_internal();
    return 0;
}

static lcd_cell_t *display_cb_get_text_buffer(void)
{
    return (lcd_cell_t *)vterm_get_direct_buffer();
}

static void display_cb_flush_input(void)
{
    vterm_input_flush(vterm_get_active());
}

static const rgb_display_callbacks_t s_display_cbs = {
    .get_text_palette = display_cb_get_text_palette,
    .enter_graphics   = display_cb_enter_graphics,
    .exit_graphics    = display_cb_exit_graphics,
    .get_text_buffer  = display_cb_get_text_buffer,
    .flush_input      = display_cb_flush_input,
};

esp_err_t my_console_init(void)
{
    // Initialize vterm system
    esp_err_t ret = vterm_init();
    if (ret != ESP_OK) return ret;

    // Link vterm buffer directly to display (zero-copy)
    // Cast: vterm_cell_t and lcd_cell_t have identical layout
    vterm_cell_t *buf = vterm_get_direct_buffer();
    if (buf) {
        rgb_display_set_buffer((lcd_cell_t *)buf);
    }

    // Register display callbacks (bridges vterm/console to display component)
    rgb_display_set_callbacks(&s_display_cbs);

    // Initialize cursor position for active VT
    int col, row, visible;
    vterm_get_cursor(vterm_get_active(), &col, &row, &visible);
    rgb_display_set_cursor(visible ? col : -1, row);

    vterm_set_switch_callback(on_vt_switch);
    
    // Register VFS
    esp_vfs_t vfs = {
        .flags = ESP_VFS_FLAG_DEFAULT,
        .write = my_console_write,
        .read = my_console_read,
        .open = my_console_open,
        .close = my_console_close,
        .fstat = my_console_fstat,
        .fcntl = my_console_fcntl,
        .fsync = my_console_fsync,
#if CONFIG_VFS_SUPPORT_TERMIOS
        .tcsetattr = my_console_tcsetattr,
        .tcgetattr = my_console_tcgetattr,
#endif
    };
    
    ret = esp_vfs_register(CONSOLE_DEV_PATH, &vfs, NULL);
    if (ret != ESP_OK) return ret;

    // Close the original stdin/stdout fds (0, 1) to free them up
    // This allows our VFS opens to get these low fd numbers
    close(STDIN_FILENO);
    close(STDOUT_FILENO);

    // Open our VFS - should get fd 0 (stdin) and fd 1 (stdout) since they're now free
    int fd_in = open(CONSOLE_DEV_PATH, O_RDONLY);
    int fd_out = open(CONSOLE_DEV_PATH, O_WRONLY);

    // Verify we got the expected fds
    if (fd_in != STDIN_FILENO || fd_out != STDOUT_FILENO) {
        // If we didn't get 0 and 1, something's wrong, but try to continue
        // Close the wrong fds and try freopen which might work better
        if (fd_in >= 0) close(fd_in);
        if (fd_out >= 0) close(fd_out);
    }

    // Redirect the stdio FILE* streams to use our VFS
    // freopen() ensures the C library's buffered I/O uses our VFS
    if (!freopen(CONSOLE_DEV_PATH, "r", stdin)) return ESP_FAIL;
    if (!freopen(CONSOLE_DEV_PATH, "w", stdout)) return ESP_FAIL;

    // Disable buffering
    setvbuf(stdin, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);

    // Redirect ESP_LOG to always use serial (bypasses stdout redirection)
    esp_log_set_vprintf(serial_log_vprintf);

    // Probe serial connectivity - if disconnected, we'll auto-skip serial writes
    probe_serial_connection();

    return ESP_OK;
}

void my_console_set_output_mode(console_output_mode_t mode)
{
    s_output_mode = mode;
}

console_output_mode_t my_console_get_output_mode(void)
{
    return s_output_mode;
}

int my_console_usb_connected(void)
{
    return s_usb_connected;
}

void my_console_usb_reconnect(void)
{
    // Reset USB detection state - next write will re-probe
    s_usb_connected = 1;
    s_usb_fail_count = 0;
}

void my_console_enter_graphics_mode(void)
{
    my_console_enter_graphics_mode_internal();
}

void my_console_exit_graphics_mode(void)
{
    my_console_exit_graphics_mode_internal();
}