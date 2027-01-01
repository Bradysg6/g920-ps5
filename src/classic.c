/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "classic.h"

#include <string.h>

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int level(uint8_t v) { return clamp((v - 128) * 32767 / 127, -32767, 32767); }

static void band(classic_effect *e, int d1, int d2, int top) /* dead band edges, 0..top across the whole range */
{
    if (d1 > d2) {
        const int t = d1;
        d1 = d2;
        d2 = t;
    }
    e->center = (int16_t)clamp((d1 + d2) * 32767 / top - 32767, -32767, 32767);
    e->band = (uint16_t)((d2 - d1) * 32767 / top);
}

/* The force for one slot from "type p0..p4"; 0 = not understood. */
static int decode(classic_effect *e, int slot, uint8_t type, const uint8_t p[5])
{
    static const uint8_t old_k[8] = {1, 2, 3, 4, 6, 8, 12, 16}; /* the older, coarser strengths, in sixteenths */
    memset(e, 0, sizeof(*e));
    e->on = 1;
    e->limit = 32767;
    int k1, k2, s1, s2, top = 15;
    switch (type) {
    case 0x00: /* one level for each slot */
        e->level = (int16_t)level(p[slot]);
        return 1;
    case 0x08: /* variable; with no ramp speed set it is a plain level */
        e->level = (int16_t)level(p[slot & 1]);
        return p[2] == 0 && p[3] == 0;
    case 0x01: case 0x0b:
        e->kind = CK_SPRING;
        k1 = p[2] & 15, k2 = p[2] >> 4;
        if (type == 0x0b) {
            band(e, p[0] << 3 | (p[3] >> 1 & 7), p[1] << 3 | p[3] >> 5, 2047);
            s1 = p[3] & 1, s2 = p[3] >> 4 & 1;
        } else {
            band(e, p[0], p[1], 255);
            s1 = p[3] & 1, s2 = p[3] >> 4 & 1;
            k1 = old_k[k1 & 7], k2 = old_k[k2 & 7], top = 16;
        }
        e->limit = (uint16_t)(p[4] * 32767 / 255);
        break;
    case 0x02: case 0x0c:
        e->kind = CK_DAMPER;
        k1 = p[0] & 15, s1 = p[1] & 1, k2 = p[2] & 15, s2 = p[3] & 1;
        if (type == 0x02)
            k1 = old_k[k1 & 7], k2 = old_k[k2 & 7], top = 16;
        else
            e->limit = (uint16_t)(p[4] * 32767 / 255);
        break;
    case 0x0e:
        e->kind = CK_FRICTION;
        k1 = p[0] * 15 / 255, k2 = p[1] * 15 / 255, s1 = p[3] & 1, s2 = p[3] >> 4 & 1;
        e->limit = (uint16_t)(p[2] * 32767 / 255);
        break;
    default:
        return 0;
    }
    e->left = (int16_t)((s1 ? -k1 : k1) * 32767 / top);
    e->right = (int16_t)((s2 ? -k2 : k2) * 32767 / top);
    return 1;
}

static void set(classic_state *s, int ch, const classic_effect *e)
{
    if (memcmp(&s->ch[ch], e, sizeof(*e))) {
        s->ch[ch] = *e;
        s->dirty |= 1u << ch;
    }
}

static void off(classic_state *s, int ch)
{
    classic_effect e = s->ch[ch];
    e.on = 0;
    set(s, ch, &e);
}

static int command(classic_state *s, const uint8_t c[7])
{
    classic_effect e;
    const int slots = c[0] >> 4, op = c[0] & 15;
    if (c[0] == 0 || c[0] == 0xf8) /* nothing, or the extended set: rev lights, range, wheel mode */
        return 1;
    int ok = 1;
    if (op == 4 || op == 5) { /* default centring spring on / off */
        e = s->ch[CLASSIC_DEFAULT];
        if (!e.kind) {
            e.kind = CK_SPRING;
            e.left = e.right = 16384;
            e.limit = 16384;
        }
        e.on = op == 4;
        set(s, CLASSIC_DEFAULT, &e);
        return 1;
    }
    if (op == 0x0e) { /* its strength: fe 0d k1 k2 limit */
        if (c[1] != 0x0d)
            return 0;
        e = s->ch[CLASSIC_DEFAULT];
        e.kind = CK_SPRING;
        e.left = (int16_t)((c[2] & 15) * 32767 / 15);
        e.right = (int16_t)((c[3] & 15) * 32767 / 15);
        e.limit = (uint16_t)(c[4] * 32767 / 255);
        set(s, CLASSIC_DEFAULT, &e);
        return 1;
    }
    for (int i = 0; i < 4; i++) {
        if (!(slots >> i & 1))
            continue;
        if (op == 1 || op == 0x0c || op == 0) { /* load and play; refresh; load only (never seen, so not played) */
            const int known = decode(&e, i, c[1], c + 2);
            ok &= known && op != 0;
            for (int k = 0; k < CK_KINDS; k++) {
                if (known && op != 0 && k == e.kind)
                    set(s, i * CK_KINDS + k, &e);
                else
                    off(s, i * CK_KINDS + k);
            }
        } else if (op == 3) {
            for (int k = 0; k < CK_KINDS; k++)
                off(s, i * CK_KINDS + k);
        } else {
            ok = 0;
        }
    }
    return ok;
}

int classic_packet(classic_state *s, const uint8_t *p, size_t n)
{
    int ok = 1;
    for (; n >= 7; p += 7, n -= 7)
        ok &= command(s, p);
    s->unknown += !ok;
    return ok;
}

static void be16(uint8_t *p, int v)
{
    p[0] = (uint8_t)((unsigned)v >> 8);
    p[1] = (uint8_t)v;
}

size_t classic_params(const classic_effect *e, uint8_t slot, int gain, uint16_t ms, uint8_t out[CLASSIC_PARAMS])
{
    static const uint8_t type[CK_KINDS] = {0x00, 0x06, 0x07, 0x08};
    const int g = e->on ? clamp(gain, 0, 100) : 0;
    memset(out, 0, CLASSIC_PARAMS);
    out[0] = slot;
    out[1] = 0x80 | type[e->kind]; /* play at once */
    be16(out + 2, ms);
    if (e->kind == CK_CONSTANT) {
        be16(out + 6, e->level * g / 100);
        return 14;
    }
    be16(out + 6, e->limit * g / 100);
    be16(out + 8, g ? e->left : 0);
    be16(out + 10, e->band);
    be16(out + 12, e->center);
    be16(out + 14, g ? e->right : 0);
    be16(out + 16, e->limit * g / 100);
    return 18;
}
