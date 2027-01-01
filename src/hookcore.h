/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Puts hookblob.c into the game's copy of Logitech's wheel library and points its eight libScePad slots at it. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hookshared.h"

typedef struct {
    const char *name;
    uint32_t slot;   /* offset in logiWheel.prx */
    uint32_t target; /* offset in libScePad.sprx */
} hook_import_t;
extern const hook_import_t hook_imports[HOOK_COUNT];

typedef struct {
    void *ctx;
    int (*read)(void *ctx, uint64_t addr, void *buf, size_t len);        /* 0 = ok */
    int (*write)(void *ctx, uint64_t addr, const void *buf, size_t len); /* 0 = written and read back */
    void (*log)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
} hook_io_t;

/* Nothing is written unless every slot, the code gap and the data gap look exactly as expected. 0 = ok. */
int hook_check(const hook_io_t *io, uint64_t wheel, uint64_t pad);
/* Writes the data, then the code, then the slots. On failure every slot is put back. 0 = ok. */
int hook_install(const hook_io_t *io, uint64_t wheel, uint64_t pad);
/* Points the slots back at Sony's functions (the unused code stays). Returns how many could not be put back. */
int hook_remove(const hook_io_t *io, uint64_t wheel, uint64_t pad);
