/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tuning.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const tuning_field TUNING[] = {
#define X(key, lo, hi, first) {#key, offsetof(tuning, key), lo, hi, first},
    TUNING_LIST(X)
#undef X
};
const size_t TUNING_COUNT = sizeof(TUNING) / sizeof(TUNING[0]);

/* each is applied on top of the first values */
const tuning_profile TUNING_PROFILES[] = {
    {"Pure G29", "strength=100\nlift=0\n"},
    {"Boosted", ""},
    {"Light cars", "strength=225\nlift=6\n"},
};
const size_t TUNING_PROFILE_COUNT = sizeof(TUNING_PROFILES) / sizeof(TUNING_PROFILES[0]);

static int *field(tuning *t, size_t i) { return (int *)(void *)((char *)t + TUNING[i].at); }

void tuning_first(tuning *t)
{
    for (size_t i = 0; i < TUNING_COUNT; i++)
        *field(t, i) = TUNING[i].first;
}

int tuning_parse(tuning *t, const char *text)
{
    int set = 0;
    while (*text) {
        const size_t line = strcspn(text, "\n"), key = strcspn(text, "=\n");
        for (size_t i = 0; key < line && i < TUNING_COUNT; i++) {
            if (strlen(TUNING[i].key) != key || memcmp(TUNING[i].key, text, key))
                continue;
            char *end;
            const long v = strtol(text + key + 1, &end, 10);
            if (end == text + key + 1 || end > text + line)
                break;
            *field(t, i) = v < TUNING[i].lo ? TUNING[i].lo : v > TUNING[i].hi ? TUNING[i].hi : (int)v;
            set++;
        }
        text += line + (text[line] == '\n');
    }
    return set;
}

size_t tuning_format(const tuning *t, char *out, size_t cap)
{
    size_t n = 0;
    for (size_t i = 0; i < TUNING_COUNT && n < cap; i++)
        n += (size_t)snprintf(out + n, cap - n, "%s=%d\n", TUNING[i].key, *field((tuning *)(uintptr_t)t, i));
    return n < cap ? n : cap - 1;
}

int tuning_force(const tuning *t, int level, int rise)
{
    const double r = rise / 100.0, full = 32767.0;
    if (!level || rise <= 0 || !t->strength)
        return 0;
    double v = abs(level) / full;
    if (t->detail != 100)
        v = pow(v, 100.0 / t->detail);
    v *= t->strength / 100.0 * r;
    v += t->lift / 100.0 * r * (v < 0.02 ? v / 0.02 : 1.0); /* the lift grows in over the first 2 % */
    const double top = t->limit / 100.0;
    const int out = (int)((v > top ? top : v) * full);
    return level < 0 ? -out : out;
}

static void put(classic_state *s, int ch, const classic_effect *e)
{
    if (memcmp(&s->ch[ch], e, sizeof(*e))) {
        s->ch[ch] = *e;
        s->dirty |= 1u << ch;
    }
}

void tuning_apply(const tuning *t, const classic_state *game, int rise, uint64_t now_ms, tuning_filter *f, classic_state *out)
{
    const double dt = now_ms - f->at > 100 ? 100 : (double)(now_ms - f->at);
    f->at = now_ms;
    /* smooth = 90 follows within about 90 ms, 0 at once */
    const double share = t->smooth ? 1 - exp(-dt / t->smooth * 2) : 1;
    for (int i = 0; i < CLASSIC_EXTRA; i++) {
        classic_effect e = game->ch[i];
        if (i < 4 * CK_KINDS && i % CK_KINDS == CK_CONSTANT) {
            double *v = &f->level[i / CK_KINDS];
            const double want = e.on ? tuning_force(t, e.level, rise) : 0;
            *v += (want - *v) * share;
            if (fabs(want - *v) < 32)
                *v = want;
            e.level = (int16_t)*v;
            e.on = e.on || e.level;
        } else {
            const int most = t->limit * 32767 / 100, s = t->strength > 100 ? 100 : t->strength;
            e.limit = (uint16_t)(e.limit * s / 100 > most ? most : e.limit * s / 100);
        }
        put(out, i, &e);
    }
    const int own[3] = {t->spring, t->damper, t->friction};
    static const uint8_t kind[3] = {CK_SPRING, CK_DAMPER, CK_FRICTION};
    for (int i = 0; i < 3; i++) {
        classic_effect e;
        memset(&e, 0, sizeof(e));
        e.on = own[i] > 0;
        e.kind = kind[i];
        e.left = e.right = (int16_t)(own[i] * 32767 / 100);
        e.limit = (uint16_t)(t->limit * 32767 / 100);
        put(out, CLASSIC_EXTRA + i, &e);
    }
}

uint16_t tuning_pedal(const tuning *t, int pedal, uint16_t v)
{
    const int *p = pedal == 0 ? &t->gas_start : pedal == 1 ? &t->brake_start : &t->clutch_start;
    const int start = p[0], end = p[1], curve = p[2];
    if (!start && end == 100 && curve == 100)
        return v;
    if (end <= start) /* both can be 50: a switch */
        return v * 100u >= 65535u * (unsigned)end ? 65535 : 0;
    double x = (v / 65535.0 - start / 100.0) / ((end - start) / 100.0);
    x = x < 0 ? 0 : x > 1 ? 1 : x;
    return (uint16_t)(pow(x, curve / 100.0) * 65535.0 + 0.5);
}
