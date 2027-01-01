/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the code placed in the game (hookblob.c) and the payload share. */
#pragma once

#include <stdint.h>

enum { H_OPEN, H_INFO, H_CLOSE, H_GETFEATURE, H_OUTPUT, H_PARSE, H_READ, H_READSTATE, HOOK_COUNT };

/* Places in logiWheel.prx as shipped with GT7: zero padding after its code and after its variables. */
#define HOOK_CODE_AT 0x36800u
#define HOOK_DATA_AT 0x4d000u
#define HOOK_ENTRY 8u /* bytes between entry points */
#define HOOK_RING 128u

typedef struct {
    uint64_t tsc; /* when it was written; 0 or old = no wheel */
    uint32_t buttons;
    uint32_t gear;
    uint16_t axis[4]; /* steer 0 = left .. 65535; gas, brake, clutch 0 = released */
} hook_sample_t;

typedef struct {
    uint32_t seq; /* its number + 1, written last */
    uint8_t type, len;
    uint8_t reserved[2];
    uint8_t data[32];
} hook_output_t;

typedef struct {
    uint64_t original[HOOK_COUNT];
    uint64_t calls[HOOK_COUNT];
    int32_t handle; /* the pad handle the library keeps for a wheel */
    uint32_t reserved;
    hook_sample_t now;
    uint64_t outputs;
    hook_output_t ring[HOOK_RING];
} hook_shared_t;
