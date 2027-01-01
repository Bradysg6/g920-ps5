/* SPDX-License-Identifier: GPL-3.0-or-later */
/* G920 controls as the console reports a G29's. */
#pragma once

#include "controls.h"
#include "hookshared.h"

static inline void wheel_to_sample(const wheel_input *in, uint32_t raw, hook_sample_t *s)
{
    static const struct { uint8_t src; uint32_t pad; } map[] = {
        {SRC_CROSS, 0x4000},      {SRC_CIRCLE, 0x2000},      {SRC_SQUARE, 0x8000}, {SRC_TRIANGLE, 0x1000},
        {SRC_UP, 0x10},           {SRC_RIGHT, 0x20},         {SRC_DOWN, 0x40},     {SRC_LEFT, 0x80},
        {SRC_LEFT_PADDLE, 0x400}, {SRC_RIGHT_PADDLE, 0x800}, {SRC_OPTIONS, 0x8},   {SRC_SHARE, 0x1},
        {SRC_L3, 0x2},            {SRC_R3, 0x4},
    };
    s->buttons = 0;
    for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (in->held & SRC_BIT(map[i].src))
            s->buttons |= map[i].pad;
    /* the H-pattern shifter: the wheel's buttons 12..17 and 18 (reverse); a G29 sends one bit per gear */
    s->gear = (raw >> 11 & 0x3f) | (raw >> 17 & 1) << 7;
    s->axis[0] = in->steer;
    for (int i = 0; i < 3; i++)
        s->axis[1 + i] = in->pedal[i];
}
