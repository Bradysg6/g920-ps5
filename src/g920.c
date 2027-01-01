/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "g920.h"

#include <string.h>

const uint8_t G920_SWITCH[5] = {0x0f, 0x00, 0x01, 0x01, 0x42};

/* ---------------------------------------------------------------- HID report descriptor */

#define USAGE(page, id) ((uint32_t)(page) << 16 | (id))
#define MAX_USAGES 64

typedef struct {
    uint32_t page, size, count;
    int32_t lo, hi;
    uint32_t hi_raw;
    uint8_t id;
} globals;

static void place(g920_layout *l, uint32_t usage, const g920_field *f)
{
    g920_field *to = NULL;
    switch (usage) {
    case USAGE(0x01, 0x30): /* X */
    case USAGE(0x02, 0xc8): to = &l->steer; break;
    case USAGE(0x01, 0x31): /* Y */
    case USAGE(0x02, 0xc4): to = &l->pedal[0]; break;
    case USAGE(0x01, 0x32): /* Z */
    case USAGE(0x02, 0xc5): to = &l->pedal[1]; break;
    case USAGE(0x01, 0x35): /* Rz */
    case USAGE(0x02, 0xc6): to = &l->pedal[2]; break;
    case USAGE(0x01, 0x39): to = &l->hat; break;
    default:
        if (usage > USAGE(0x09, 0) && usage <= USAGE(0x09, G920_MAX_BUTTONS)) {
            const int b = (int)(usage & 0xffff);
            to = &l->button[b - 1];
            if (b > l->nbuttons)
                l->nbuttons = b;
        }
    }
    if (to && !to->size)
        *to = *f;
}

int g920_parse_descriptor(const uint8_t *d, size_t n, g920_layout *l)
{
    globals g = {0}, stack[4];
    int depth = 0;
    uint32_t usages[MAX_USAGES], umin = 0, umax = 0;
    int nusages = 0, have_range = 0;
    static uint32_t in_bits[256], out_bits[256];
    memset(in_bits, 0, sizeof(in_bits));
    memset(out_bits, 0, sizeof(out_bits));
    memset(l, 0, sizeof(*l));

    for (size_t i = 0; i < n;) {
        const uint8_t b = d[i];
        if (b == 0xfe) { /* long item */
            if (i + 1 >= n)
                break;
            i += 3u + d[i + 1];
            continue;
        }
        const size_t sz = (b & 3) == 3 ? 4 : (b & 3);
        if (i + 1 + sz > n)
            break;
        uint32_t v = 0;
        for (size_t k = 0; k < sz; k++)
            v |= (uint32_t)d[i + 1 + k] << (8 * k);
        const int32_t s = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
        const uint32_t usage = sz == 4 ? v : USAGE(g.page, v);
        i += 1 + sz;
        switch (b & 0xfc) {
        case 0x04: g.page = v & 0xffff; break;
        case 0x14: g.lo = s; break;
        case 0x24: g.hi = s; g.hi_raw = v; break;
        case 0x74: g.size = v; break;
        case 0x84: g.id = (uint8_t)v; break;
        case 0x94: g.count = v; break;
        case 0xa4: if (depth < 4) stack[depth++] = g; break;
        case 0xb4: if (depth > 0) g = stack[--depth]; break;
        case 0x08: if (nusages < MAX_USAGES) usages[nusages++] = usage; break;
        case 0x18: umin = usage; have_range |= 1; break;
        case 0x28: umax = usage; have_range |= 2; break;
        case 0x80: /* Input */
            if (g.size > 32 || g.count > 1024)
                return 0;
            /* variable data only: bit 0 = constant (padding), bit 1 = variable */
            for (uint32_t k = 0; (v & 3) == 2 && k < g.count; k++) {
                uint32_t u;
                if (have_range == 3) {
                    if (umin + k > umax)
                        break;
                    u = umin + k;
                } else if (nusages) {
                    u = usages[k < (uint32_t)nusages ? k : (uint32_t)nusages - 1];
                } else {
                    break;
                }
                g920_field f;
                memset(&f, 0, sizeof(f));
                f.id = g.id;
                f.bit = (uint16_t)(in_bits[g.id] + k * g.size + (g.id ? 8 : 0));
                f.size = (uint8_t)g.size;
                f.lo = g.lo;
                /* 0..0xffff is often written as a 2-byte item, which would read as -1 */
                f.hi = g.hi < g.lo ? (int32_t)g.hi_raw : g.hi;
                place(l, u, &f);
            }
            in_bits[g.id] += g.size * g.count;
            break;
        case 0x90: /* Output */
            if (g.size > 32 || g.count > 1024)
                return 0;
            out_bits[g.id] += g.size * g.count;
            break;
        default: break;
        }
        if ((b & 0x0c) == 0) { /* a main item ends the local ones */
            nusages = have_range = 0;
            umin = umax = 0;
        }
    }
    l->out_long = out_bits[HIDPP_LONG] ? (int)(1 + (out_bits[HIDPP_LONG] + 7) / 8) : 0;
    l->out_very_long = out_bits[HIDPP_VERY_LONG] ? (int)(1 + (out_bits[HIDPP_VERY_LONG] + 7) / 8) : 0;
    return l->steer.size && l->steer.hi > l->steer.lo && l->pedal[0].size && l->pedal[1].size;
}

/* ---------------------------------------------------------------- input reports */

static int get(const g920_field *f, const uint8_t *r, size_t len, int64_t *out)
{
    if (!f->size || (f->id && r[0] != f->id) || (size_t)(f->bit + f->size + 7) / 8 > len)
        return 0;
    uint64_t v = 0;
    for (int i = 0; i < f->size; i++)
        v |= (uint64_t)(r[(f->bit + i) / 8] >> ((f->bit + i) % 8) & 1) << i;
    int64_t s = (int64_t)v;
    if (f->lo < 0 && v >> (f->size - 1))
        s -= (int64_t)1 << f->size;
    *out = s;
    return 1;
}

/* 0..65535 over the field's range */
static uint16_t scale(const g920_field *f, int64_t v)
{
    if (f->hi <= f->lo || v <= f->lo)
        return 0;
    if (v >= f->hi)
        return 65535;
    return (uint16_t)((v - f->lo) * 65535 / ((int64_t)f->hi - f->lo));
}

int g920_read(const g920_layout *l, const uint8_t *r, size_t len, wheel_input *in, uint32_t *raw_buttons)
{
    /* Order: Linux evdev codes 0x120.. (A B X Y, right paddle, left paddle, Menu, View, RSB, LSB, Xbox).
     * Buttons after these belong to the separate H-pattern shifter. */
    static const uint8_t src[] = {SRC_CROSS,       SRC_CIRCLE,  SRC_SQUARE, SRC_TRIANGLE, SRC_RIGHT_PADDLE,
                                  SRC_LEFT_PADDLE, SRC_OPTIONS, SRC_SHARE,  SRC_R3,       SRC_L3, SRC_PS};
    static const uint32_t hat[8] = {
        SRC_BIT(SRC_UP),   SRC_BIT(SRC_UP) | SRC_BIT(SRC_RIGHT),  SRC_BIT(SRC_RIGHT), SRC_BIT(SRC_DOWN) | SRC_BIT(SRC_RIGHT),
        SRC_BIT(SRC_DOWN), SRC_BIT(SRC_DOWN) | SRC_BIT(SRC_LEFT), SRC_BIT(SRC_LEFT),  SRC_BIT(SRC_UP) | SRC_BIT(SRC_LEFT),
    };
    int64_t v;
    if (!r || !len || !get(&l->steer, r, len, &v))
        return 0;
    wheel_input w;
    memset(&w, 0, sizeof(w));
    w.steer = scale(&l->steer, v);
    for (int i = 0; i < 3; i++)
        if (get(&l->pedal[i], r, len, &v))
            w.pedal[i] = (uint16_t)(65535 - scale(&l->pedal[i], v)); /* the wheel sends the maximum when released */
    if (get(&l->hat, r, len, &v) && v >= l->hat.lo && v - l->hat.lo < 8)
        w.held |= hat[v - l->hat.lo];
    uint32_t raw = 0;
    for (int i = 0; i < l->nbuttons; i++)
        if (get(&l->button[i], r, len, &v) && v) {
            raw |= 1u << i;
            if (i < (int)sizeof(src))
                w.held |= SRC_BIT(src[i]);
        }
    if (raw_buttons)
        *raw_buttons = raw;
    *in = w;
    return 1;
}

/* ---------------------------------------------------------------- HID++ */

size_t hidpp_request(const g920_layout *l, uint8_t out[HIDPP_MAX], uint8_t feature, uint8_t func,
                     const uint8_t *params, size_t n)
{
    const int is_long = n <= 16;
    const int len = is_long ? l->out_long : l->out_very_long;
    if (len < 4 || len > HIDPP_MAX || n > (size_t)len - 4)
        return 0;
    memset(out, 0, HIDPP_MAX);
    out[0] = is_long ? HIDPP_LONG : HIDPP_VERY_LONG;
    out[1] = 0xff; /* the device itself */
    out[2] = feature;
    out[3] = func;
    if (n)
        memcpy(out + 4, params, n);
    return (size_t)len;
}

int hidpp_answer(const uint8_t *r, size_t len, uint8_t feature, uint8_t func, const uint8_t **params)
{
    if (len < 7 || (r[0] != HIDPP_LONG && r[0] != HIDPP_VERY_LONG && r[0] != 0x10))
        return 0;
    /* errors: ff (HID++ 2) or 8f (HID++ 1), then the request's feature and function, then the code */
    if ((r[2] == 0xff || r[2] == 0x8f) && r[3] == feature && r[4] == func)
        return r[5] ? -(int)r[5] : -1;
    if (r[2] != feature || r[3] != func)
        return 0;
    *params = r + 4;
    return 1;
}

void ff_condition(uint8_t p[FF_CONDITION_LEN], uint8_t slot, uint8_t type, int pct)
{
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    const uint32_t m = 65535u * (uint32_t)pct / 100u;
    memset(p, 0, FF_CONDITION_LEN); /* no delay, no end, no dead band, centred */
    p[0] = slot;
    p[1] = type | 0x80; /* start at once */
    /* saturation = m / 2 and slope = a quarter of it, as hidpp_ff_set_autocenter does */
    p[6] = p[16] = (uint8_t)(m >> 9);
    p[7] = p[17] = (uint8_t)(m >> 1);
    p[8] = p[14] = (uint8_t)(m >> 11);
    p[9] = p[15] = (uint8_t)(m >> 3);
}
