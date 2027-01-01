/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the driver can adjust, and what it does to the game's forces and to the pedals. No console calls. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "classic.h"

/*  key, lowest, highest, first value */
#define TUNING_LIST(X)                                                                                                 \
    X(strength, 0, 300, 150)  /* % of what the game asks */                                                            \
    X(limit, 10, 100, 100)    /* % of the wheel's full force never passed */                                           \
    X(lift, 0, 15, 4)         /* % of full added to weak forces, against gear friction */                              \
    X(detail, 50, 200, 100)   /* % : over 100 raises small forces more than big ones */                                \
    X(smooth, 0, 90, 0)       /* % */                                                                                  \
    X(spring, 0, 100, 0) X(damper, 0, 100, 0) X(friction, 0, 100, 0) /* effects of the wheel itself, on top */         \
    X(range, 180, 900, 900)   /* degrees, lock to lock */                                                              \
    X(gas_start, 0, 50, 0) X(gas_end, 50, 100, 100) X(gas_curve, 50, 200, 100)                                         \
    X(brake_start, 0, 50, 0) X(brake_end, 50, 100, 100) X(brake_curve, 50, 200, 100)                                   \
    X(clutch_start, 0, 50, 0) X(clutch_end, 50, 100, 100) X(clutch_curve, 50, 200, 100)

typedef struct {
#define X(key, lo, hi, first) int key;
    TUNING_LIST(X)
#undef X
} tuning;

typedef struct {
    const char *key;
    size_t at;
    int lo, hi, first;
} tuning_field;
extern const tuning_field TUNING[];
extern const size_t TUNING_COUNT;

void tuning_first(tuning *t);
/* "key=value" lines. Values are kept to their range, unknown keys skipped. Returns how many were set. */
int tuning_parse(tuning *t, const char *text);
size_t tuning_format(const tuning *t, char *out, size_t cap);

/* Forces: the game's in, the wheel's out. rise is 0..100, the share of the strength allowed so far. */
#define TUNING_SPRING CLASSIC_EXTRA
#define TUNING_DAMPER (CLASSIC_EXTRA + 1)
#define TUNING_FRICTION (CLASSIC_EXTRA + 2)
int tuning_force(const tuning *t, int level, int rise);
typedef struct {
    double level[4];
    uint64_t at;
} tuning_filter;
void tuning_apply(const tuning *t, const classic_state *game, int rise, uint64_t now_ms, tuning_filter *f, classic_state *out);
/* 0 = gas, 1 = brake, 2 = clutch; 0 = released .. 65535 = floored */
uint16_t tuning_pedal(const tuning *t, int pedal, uint16_t v);

/* Profiles that are always there. */
typedef struct {
    const char *name, *text;
} tuning_profile;
extern const tuning_profile TUNING_PROFILES[];
extern const size_t TUNING_PROFILE_COUNT;
