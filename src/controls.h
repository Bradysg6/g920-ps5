/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A wheel's controls, named as on a PlayStation wheel. From WheelPad (WheelSupport). */
#pragma once

#include <stdint.h>

enum {
    SRC_CROSS, SRC_CIRCLE, SRC_SQUARE, SRC_TRIANGLE,
    SRC_UP, SRC_RIGHT, SRC_DOWN, SRC_LEFT,
    SRC_LEFT_PADDLE, SRC_RIGHT_PADDLE,
    SRC_SHARE, SRC_OPTIONS, SRC_L3, SRC_R3, SRC_PS,
};
#define SRC_BIT(s) (1u << (s))

typedef struct {
    uint32_t held;     /* SRC_BIT of every button held */
    uint16_t steer;    /* 0 = full left .. 65535 = full right */
    uint16_t pedal[3]; /* gas, brake, clutch: 0 = released .. 65535 = floored */
} wheel_input;
