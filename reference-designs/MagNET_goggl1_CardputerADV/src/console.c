/*
 * console.c: the ok> console on the S3's USB-serial-JTAG.
 * Same rule as goggl1 (v0.5.9): output must never stall when no host is
 * reading, so skip USB when nothing is attached and never wait long.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "driver/usb_serial_jtag.h"
#include "hal/usb_serial_jtag_ll.h"
#include "console.h"

void console_install(void)
{
    /* Under M5Launcher we start from a software CPU reset, which leaves the
     * USB-serial-JTAG peripheral as Launcher's Arduino USB CDC set it: its
     * interrupt sources still enabled. The IDF ISR does not service those, so
     * they fire forever and the interrupt watchdog resets us (seen 2026-12-18).
     * Start from a quiet peripheral. */
    usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
    usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
    usb_serial_jtag_driver_config_t cfg = { .tx_buffer_size = 512, .rx_buffer_size = 256 };
    usb_serial_jtag_driver_install(&cfg);
}

int console_getchar(void)
{
    uint8_t b;
    int n = usb_serial_jtag_read_bytes(&b, 1, pdMS_TO_TICKS(10));
    return n > 0 ? b : -1;
}

void console_putchar(int c)
{
    if (!usb_serial_jtag_is_connected()) return;
    uint8_t ch = (uint8_t)c;
    usb_serial_jtag_write_bytes(&ch, 1, pdMS_TO_TICKS(2));
}

void con_print(const char *s)
{
    for (; *s; s++) {
        if (*s == '\n') console_putchar('\r');
        console_putchar(*s);
    }
}

void con_printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    con_print(buf);
}
