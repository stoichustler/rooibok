/*
 * Copyright (c) 2026 The Fuchsia Authors
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 */
#include <dev/uart.h>
#include <platform/debug.h>

void platform_dputc(char c) {
    if (c == '\n') {
        uart_putc(0, '\r');
    }
    uart_putc(0, c);
}

int platform_dgetc(char *c, bool wait) {
    int ret = uart_getc(0, wait);
    if (ret < 0) {
        return ret;
    }
    *c = (char)ret;
    return 0;
}
