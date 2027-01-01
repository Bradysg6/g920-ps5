/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Logitech's classic wheel commands (what a G29 is sent: 7 bytes, four force slots) as G920 HID++ 0x8123 effects.
 * Formats as in Linux's hid-lg4ff.c and berarma's new-lg4ff. In both languages a positive force turns the wheel left. */
#pragma once

#include <stddef.h>
#include <stdint.h>

enum { CK_CONSTANT, CK_SPRING, CK_DAMPER, CK_FRICTION, CK_KINDS };
/* one channel for each slot and kind, one for the wheel's default centring spring, three for tuning.c */
#define CLASSIC_DEFAULT (4 * CK_KINDS)
#define CLASSIC_EXTRA (CLASSIC_DEFAULT + 1)
#define CLASSIC_CHANNELS (CLASSIC_EXTRA + 3)
#define CLASSIC_PARAMS 18

typedef struct {
    uint8_t on, kind;
    int16_t level;                /* constant: 32767 = full, left */
    int16_t left, right;          /* coefficients */
    int16_t center;               /* spring: middle and half width of the dead band */
    uint16_t band, limit;         /* limit = most force, 32767 = full */
} classic_effect;

typedef struct {
    classic_effect ch[CLASSIC_CHANNELS];
    uint32_t dirty; /* channels that changed; the reader clears it */
    unsigned unknown;
} classic_state;

/* One output packet without its leading 0x30. Returns 0 if a command in it was not understood. */
int classic_packet(classic_state *s, const uint8_t *p, size_t n);
/* FF_DOWNLOAD parameters; slot 0 = new. gain 0..100 percent. An effect that is off has no strength. ms 0 = no end. */
size_t classic_params(const classic_effect *e, uint8_t slot, int gain, uint16_t ms, uint8_t out[CLASSIC_PARAMS]);
