/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Changing the force from the wheel: hold View and press up or down. */
#pragma once

#include "hookshared.h"

#define STRENGTH_MIN 0
#define STRENGTH_MAX 300
#define STRENGTH_STEP 25

typedef struct {
    int percent;
    uint32_t hidden; /* d-pad presses the game must not see until they are let go */
    uint32_t before;
} strength_t;

/* Takes View, and the d-pad while View is held, away from the game. Returns 1 if up or down was just pressed. */
static inline int strength_buttons(strength_t *t, uint32_t *buttons)
{
    const uint32_t pad = *buttons & 0xf0, pressed = pad & ~t->before;
    t->before = pad;
    t->hidden &= pad;
    int changed = 0;
    if (*buttons & 1) {
        t->hidden |= pad;
        if (pressed & 0x50) {
            t->percent += pressed & 0x10 ? STRENGTH_STEP : -STRENGTH_STEP;
            t->percent = t->percent < STRENGTH_MIN ? STRENGTH_MIN : t->percent > STRENGTH_MAX ? STRENGTH_MAX : t->percent;
            changed = 1;
        }
    }
    *buttons &= ~(1u | t->hidden);
    return changed;
}
