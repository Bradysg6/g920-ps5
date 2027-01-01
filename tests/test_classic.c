/* SPDX-License-Identifier: GPL-3.0-or-later */
/* With a wheelg29 1 log as argument, also replays every command a game sent. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/classic.h"
#include "../src/strength.h"

static int16_t be(const uint8_t *p) { return (int16_t)(p[0] << 8 | p[1]); }
#define P(...) classic_packet(&s, (const uint8_t[28]){__VA_ARGS__}, 28)

int main(int argc, char **argv)
{
    classic_state s;
    uint8_t o[CLASSIC_PARAMS];
    memset(&s, 0, sizeof(s));
    /* GT7's start-up */
    assert(P(0xf3) && P(0xf4) && s.ch[CLASSIC_DEFAULT].on && P(0xf8, 0x04, 1) && P(0xf8, 3) && P(0xf8, 0x12, 1) && P(0xf5));
    assert(!s.ch[CLASSIC_DEFAULT].on && P(0x13));
    assert(P(0x21, 0x0b, 0x7f, 0x7f, 0xff, 0xee, 0x60));
    const classic_effect *sp = &s.ch[1 * CK_KINDS + CK_SPRING], *f = &s.ch[CK_CONSTANT];
    assert(sp->on && sp->left == 32767 && sp->right == 32767 && abs(sp->center) < 32 && sp->band == 0 && sp->limit == 0x60 * 32767 / 255);
    assert(classic_params(sp, 5, 50, 1500, o) == 18 && o[0] == 5 && o[1] == 0x86 && be(o + 2) == 1500 && be(o + 6) == sp->limit / 2 &&
           be(o + 8) == 32767 && be(o + 14) == 32767);
    assert(P(0x23, 0x0b, 0x7f, 0x7f, 0xff, 0xee, 0x60) && !sp->on);
    assert(classic_params(sp, 5, 100, 1500, o) == 18 && !be(o + 6) && !be(o + 8) && !be(o + 14));
    /* the steering force: 0x80 is none, more is left, less is right */
    s.dirty = 0;
    assert(P(0x11, 0x08, 0x80, 0x80) && f->on && f->level == 0 && s.dirty == 1);
    assert(P(0x11, 0x08, 0xff, 0x80) && f->level == 32767 && P(0x11, 0x08, 0x00, 0x80) && f->level == -32767);
    assert(P(0x11, 0x08, 0xc0, 0x80) && f->level > 16000 && f->level < 17000);
    assert(classic_params(f, 0, 50, 1500, o) == 14 && o[1] == 0x80 && be(o + 6) == f->level / 2);
    s.dirty = 0;
    assert(P(0x11, 0x08, 0xc0, 0x80) && s.dirty == 0); /* no change, nothing to send */
    assert(P(0x13) && !f->on && s.dirty == 1);
    /* the other kinds; changing the kind ends the old force of that slot */
    assert(P(0x11, 0x08, 0xc0, 0x80) && P(0x11, 0x0c, 0x0f, 0, 0x0f, 0, 0xff) && !f->on && s.ch[CK_DAMPER].on && s.ch[CK_DAMPER].left == 32767);
    assert(P(0x41, 0x0e, 0xff, 0xff, 0x80, 0) && s.ch[2 * CK_KINDS + CK_FRICTION].on);
    assert(P(0xf1, 0x00, 0x90, 0x70, 0x80, 0xff) && s.ch[CK_KINDS].level < 0 && s.ch[3 * CK_KINDS].level == 32767);
    assert(P(0xf3));
    for (int i = 0; i < CLASSIC_DEFAULT; i++)
        assert(!s.ch[i].on);
    assert(s.unknown == 0 && !P(0x11, 0x77) && s.unknown == 1);

    s.ch[0] = (classic_effect){.on = 0, .level = 20000};
    assert(classic_params(&s.ch[0], 1, 150, 0, o) == 14 && be(o + 6) == 0);
    s.ch[0].on = 1;
    assert(classic_params(&s.ch[0], 1, 0, 0, o) == 14 && be(o + 6) == 0);
    /* View + up/down: one step a press, hidden from the game until let go */
    strength_t st = {150, 0, 0};
    uint32_t b = 0x4010;
    assert(!strength_buttons(&st, &b) && b == 0x4010);
    b = 1; assert(!strength_buttons(&st, &b) && b == 0);
    b = 0x4011; assert(strength_buttons(&st, &b) && st.percent == 175 && b == 0x4000);
    b = 0x11; assert(!strength_buttons(&st, &b) && st.percent == 175 && b == 0);
    b = 0x10; assert(!strength_buttons(&st, &b) && b == 0);
    b = 0; assert(!strength_buttons(&st, &b));
    b = 0x10; assert(!strength_buttons(&st, &b) && b == 0x10 && st.percent == 175);
    for (int i = 0; i < 20; i++) {
        b = 1; strength_buttons(&st, &b);
        b = 0x41; assert(strength_buttons(&st, &b));
    }
    assert(st.percent == STRENGTH_MIN);

    if (argc > 1) {
        FILE *in = fopen(argv[1], "r");
        assert(in);
        memset(&s, 0, sizeof(s));
        char line[512];
        int n = 0, lo = 0, hi = 0, springs = 0;
        while (fgets(line, sizeof(line), in)) {
            const char *h = strstr(line, "same): ");
            if (!h)
                continue;
            uint8_t b[32];
            char *q = (char *)h + 7;
            for (int i = 0; i < 32; i++)
                b[i] = (uint8_t)strtoul(q, &q, 16);
            assert(b[0] == 0x30 && classic_packet(&s, b + 1, 28));
            n++;
            if (b[1] == 0x11)
                assert(f->on && f->level == (b[3] - 128) * 32767 / 127);
            if (b[1] == 0x13)
                assert(!f->on);
            springs += b[1] == 0x21 && sp->on;
            lo = f->on && f->level < lo ? f->level : lo;
            hi = f->on && f->level > hi ? f->level : hi;
        }
        printf("replay: %d commands, all understood; force %d%%..%d%%, %d springs\n", n, lo * 100 / 32767, hi * 100 / 32767, springs);
        fclose(in);
    }
    puts("classic ok");
    return 0;
}
