/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/tuning.h"

int main(void)
{
    tuning t, u;
    char b[1024];
    tuning_first(&t);
    assert(t.strength == 150 && t.range == 900 && t.gas_end == 100);
    assert(tuning_parse(&t, "strength=9999\nrange=-5\nnope=3\nlift=x\nlift\n=4\nstrengthy=1\ngas_curve=80") == 3);
    assert(t.strength == 300 && t.range == 180 && t.lift == 4 && t.gas_curve == 80);
    tuning_format(&t, b, sizeof(b));
    tuning_first(&u);
    assert(tuning_parse(&u, b) == (int)TUNING_COUNT && !memcmp(&t, &u, sizeof(t)));

    tuning_first(&t); /* a pure G29 changes nothing */
    tuning_parse(&t, TUNING_PROFILES[0].text);
    for (int v = -32767; v <= 32767; v++)
        assert(abs(tuning_force(&t, v, 100) - v) <= 1);
    for (int s = 0; s <= 300; s += 50)
        for (int l = 0; l <= 15; l += 5)
            for (int d = 50; d <= 200; d += 50)
                for (int top = 10; top <= 100; top += 45) {
                    t.strength = s, t.lift = l, t.detail = d, t.limit = top;
                    int last = 0;
                    assert(!tuning_force(&t, 0, 100) && !tuning_force(&t, 9000, 0));
                    for (int v = 1; v <= 32767; v += 7) {
                        const int f = tuning_force(&t, v, 100);
                        assert(f >= last && f <= 32767 * top / 100 + 1 && tuning_force(&t, -v, 100) == -f);
                        last = f;
                    }
                }

    classic_state g, o;
    tuning_filter f;
    memset(&g, 0, sizeof(g)), memset(&o, 0, sizeof(o)), memset(&f, 0, sizeof(f));
    tuning_first(&t);
    t.strength = 100, t.lift = 0;
    const uint8_t on[7] = {0x11, 0x08, 0xff, 0x80}, off[7] = {0x13}, spring[7] = {0x21, 0x0b, 0x7f, 0x7f, 0xff, 0xee, 0x60};
    classic_packet(&g, on, 7);
    tuning_apply(&t, &g, 100, 1000, &f, &o);
    assert(o.ch[0].on && o.ch[0].level == 32767 && o.dirty & 1);
    o.dirty = 0;
    tuning_apply(&t, &g, 100, 1004, &f, &o);
    assert(!o.dirty); /* nothing new, nothing to send */
    t.smooth = 90;
    classic_packet(&g, off, 7);
    tuning_apply(&t, &g, 100, 1008, &f, &o);
    assert(o.ch[0].on && o.ch[0].level > 25000 && o.ch[0].level < 32767);
    for (int i = 0; i < 200; i++)
        tuning_apply(&t, &g, 100, 1008 + 4 * (uint64_t)i, &f, &o);
    assert(!o.ch[0].on && !o.ch[0].level); /* fades out, then ends */
    classic_packet(&g, spring, 7);
    t.limit = 20, t.damper = 50;
    tuning_apply(&t, &g, 100, 3000, &f, &o);
    assert(o.ch[CK_KINDS + CK_SPRING].on && o.ch[CK_KINDS + CK_SPRING].limit == 6553);
    assert(o.ch[TUNING_DAMPER].on && o.ch[TUNING_DAMPER].left == 16383 && !o.ch[TUNING_SPRING].on);
    t.strength = 0;
    tuning_apply(&t, &g, 100, 3004, &f, &o);
    assert(!o.ch[CK_KINDS + CK_SPRING].limit);

    tuning_first(&t);
    for (int v = 0; v <= 65535; v++)
        assert(tuning_pedal(&t, 1, (uint16_t)v) == v);
    t.brake_start = 10, t.brake_end = 80, t.brake_curve = 200;
    assert(!tuning_pedal(&t, 1, 6000) && tuning_pedal(&t, 1, 53000) == 65535 && tuning_pedal(&t, 0, 6000) == 6000);
    for (int v = 1; v <= 65535; v++)
        assert(tuning_pedal(&t, 1, (uint16_t)v) >= tuning_pedal(&t, 1, (uint16_t)(v - 1)));
    t.gas_start = t.gas_end = 50;
    assert(!tuning_pedal(&t, 0, 30000) && tuning_pedal(&t, 0, 33000) == 65535);
    puts("tuning ok");
    return 0;
}
