/*
 * Copyright (c) 2008-2015 Travis Geiselbrecht
 *
 * Use of this source code is governed by a MIT-style
 * license that can be found in the LICENSE file or at
 * https://opensource.org/licenses/MIT
 */
#include <lib/io.h>

#include <lk/err.h>
#include <ctype.h>
#include <lk/debug.h>
#include <assert.h>
#include <lk/list.h>
#include <stdio.h>
#include <string.h>
#include <lib/cbuf.h>
#include <arch/ops.h>
#include <platform.h>
#include <platform/debug.h>
#include <kernel/thread.h>
#include <lk/init.h>

/* routines for dealing with main console io */

static spin_lock_t print_spin_lock = 0;
static struct list_node print_callbacks = LIST_INITIAL_VALUE(print_callbacks);

#if CONSOLE_HAS_INPUT_BUFFER
#ifndef CONSOLE_BUF_LEN
#define CONSOLE_BUF_LEN 256
#endif

/* global input circular buffer */
cbuf_t console_input_cbuf;
static uint8_t console_cbuf_buf[CONSOLE_BUF_LEN];
#endif // CONSOLE_HAS_INPUT_BUFFER

#if LK_BOOTLOADER
#define LK_LOG_PREFIX " HEE: "
#elif LK_TRUSTY_TEE
#define LK_LOG_PREFIX " TEE: "
#endif

#ifdef LK_LOG_PREFIX
static int lk_log_bol = 1;

static void out_prefix(void) {
    const char *p;
#if LK_BOOTLOADER || LK_TRUSTY_TEE
    char ts[16];
    lk_time_t t;
    int i;
#endif

    if (!lk_log_bol) {
        return;
    }
#if LK_BOOTLOADER || LK_TRUSTY_TEE
    t = current_time();
    snprintf(ts, sizeof(ts), "[%05d.%03d]", (int)(t / 1000U), (int)(t % 1000U));
    for (i = 0; ts[i] != '\0'; i++) {
        platform_dputc(ts[i]);
    }
#endif
    for (p = LK_LOG_PREFIX; *p != '\0'; p++) {
        platform_dputc(*p);
    }
    lk_log_bol = 0;
}
#endif

/* print lock must be held when invoking out, outs, outc */
static void out_count(const char *str, size_t len) {
    print_callback_t *cb;

    /* print to any registered loggers */
    if (!list_is_empty(&print_callbacks)) {
        arch_interrupt_saved_state_t state = spin_lock_irqsave(&print_spin_lock);

        list_for_every_entry(&print_callbacks, cb, print_callback_t, entry) {
            if (cb->print)
                cb->print(cb, str, len);
        }

        spin_unlock_irqrestore(&print_spin_lock, state);
    }

#if CONSOLE_OUTPUT_TO_PLATFORM_PUTC
    size_t i;
    /* write out the serial port */
    for (i = 0; i < len; i++) {
#ifdef LK_LOG_PREFIX
        out_prefix();
#endif
        platform_dputc(str[i]);
#ifdef LK_LOG_PREFIX
        if (str[i] == '\n') {
            lk_log_bol = 1;
        }
#endif
    }
#endif
}

void register_print_callback(print_callback_t *cb) {
    arch_interrupt_saved_state_t state = spin_lock_irqsave(&print_spin_lock);

    list_add_head(&print_callbacks, &cb->entry);

    spin_unlock_irqrestore(&print_spin_lock, state);
}

void unregister_print_callback(print_callback_t *cb) {
    arch_interrupt_saved_state_t state = spin_lock_irqsave(&print_spin_lock);

    list_delete(&cb->entry);

    spin_unlock_irqrestore(&print_spin_lock, state);
}

static ssize_t __debug_stdio_write(io_handle_t *io, const char *s, size_t len) {
    out_count(s, len);
    return len;
}

static ssize_t __debug_stdio_read(io_handle_t *io, char *s, size_t len) {
    if (len == 0)
        return 0;

#if CONSOLE_HAS_INPUT_BUFFER
    ssize_t err = cbuf_read(&console_input_cbuf, s, len, true);
    return err;
#else
    int err = platform_dgetc(s, true);
    if (err < 0)
        return err;

    return 1;
#endif
}

#if CONSOLE_HAS_INPUT_BUFFER
static void console_init_hook(uint level) {
    cbuf_initialize_etc(&console_input_cbuf, sizeof(console_cbuf_buf), console_cbuf_buf);
}

LK_INIT_HOOK(console, console_init_hook, LK_INIT_LEVEL_PLATFORM_EARLY - 1);
#endif

/* global console io handle */
static const io_handle_hooks_t console_io_hooks = {
    .write  = __debug_stdio_write,
    .read   = __debug_stdio_read,
};

io_handle_t console_io = IO_HANDLE_INITIAL_VALUE(&console_io_hooks);

