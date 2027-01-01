/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The descriptor below is made up in the G920's style (not captured from one): report ID 1, hat, 10 + 1 buttons,
 * padding, 16-bit steering, 8-bit pedals, HID++ reports 0x11 and 0x12. */
#undef NDEBUG
#include "../src/g920.h"
#include "../src/wheelmap.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t DESC[] = {
    0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x01,
    0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3b, 0x01, 0x65, 0x14, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0x65, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x13, 0x25, 0x01, 0x75, 0x01, 0x95, 0x13, 0x81, 0x02, /* 19 buttons */
    0x95, 0x01, 0x81, 0x03,                                                                         /* 1 bit padding */
    0x05, 0x01, 0x09, 0x30, 0x27, 0xff, 0xff, 0x00, 0x00, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x03, 0x81, 0x02, 0xc0,
    0x06, 0x43, 0xff, 0x0a, 0x02, 0x06, 0xa1, 0x01, 0x85, 0x11, 0x75, 0x08, 0x95, 0x13, 0x15, 0x00, 0x26, 0xff, 0x00,
    0x09, 0x02, 0x81, 0x00, 0x09, 0x02, 0x91, 0x00, 0xc0,
    0x0a, 0x04, 0x06, 0xa1, 0x01, 0x85, 0x12, 0x95, 0x3f, 0x09, 0x04, 0x81, 0x00, 0x09, 0x04, 0x91, 0x00, 0xc0,
};

static void rest(uint8_t r[9])
{
    const uint8_t v[9] = {1, 0x08, 0, 0, 0x00, 0x80, 0xff, 0xff, 0xff};
    memcpy(r, v, 9);
}

int main(void)
{
    g920_layout l;
    wheel_input in;
    uint32_t raw;
    uint8_t r[9];
    assert(g920_parse_descriptor(DESC, sizeof(DESC), &l));
    assert(l.steer.bit == 32 && l.steer.size == 16 && l.nbuttons == 19 && l.out_long == 20 && l.out_very_long == 64);
    /* cut short anywhere: never reads outside (the sanitizers watch) */
    for (size_t n = 0; n < sizeof(DESC); n++) {
        g920_layout x;
        (void)g920_parse_descriptor(DESC, n, &x);
    }

    /* at rest */
    rest(r);
    assert(g920_read(&l, r, 9, &in, &raw) && raw == 0 && in.held == 0 && in.steer == 32768);
    hook_sample_t s;
    wheel_to_sample(&in, raw, &s);
    assert(!s.buttons && !s.gear && s.axis[0] == 32768 && !s.axis[1] && !s.axis[2] && !s.axis[3]);

    /* steering and pedals */
    r[4] = r[5] = 0;
    assert(g920_read(&l, r, 9, &in, NULL) && in.steer == 0);
    r[4] = r[5] = 0xff;
    for (int i = 0; i < 3; i++) {
        r[6] = r[7] = r[8] = 0xff;
        r[6 + i] = 0;
        assert(g920_read(&l, r, 9, &in, NULL) && in.steer == 65535);
        wheel_to_sample(&in, 0, &s);
        for (int k = 0; k < 3; k++)
            assert(s.axis[1 + k] == (k == i ? 65535 : 0));
    }

    /* every button, one at a time, as the console reports a G29's. The Xbox button is not passed on; 12..18 are the
     * H-pattern shifter's gears. */
    const uint32_t want[19] = {0x4000, 0x2000, 0x8000, 0x1000, 0x800, 0x400, 0x8, 0x1, 0x4, 0x2};
    const uint32_t gear[19] = {[11] = 1, [12] = 2, [13] = 4, [14] = 8, [15] = 16, [16] = 32, [17] = 128};
    for (int i = 0; i < 19; i++) {
        rest(r);
        r[(12 + i) / 8] |= (uint8_t)(1 << (12 + i) % 8);
        assert(g920_read(&l, r, 9, &in, &raw) && raw == 1u << i);
        wheel_to_sample(&in, raw, &s);
        assert(s.buttons == want[i] && s.gear == gear[i]);
    }
    const uint32_t hats[8] = {0x10, 0x30, 0x20, 0x60, 0x40, 0xc0, 0x80, 0x90};
    for (int i = 0; i < 8; i++) {
        rest(r);
        r[1] = (uint8_t)i;
        assert(g920_read(&l, r, 9, &in, NULL));
        wheel_to_sample(&in, 0, &s);
        assert(s.buttons == hats[i]);
    }

    /* not an input report: wrong ID, or too short to hold the steering */
    rest(r);
    in.steer = 7;
    assert(!g920_read(&l, r, 5, &in, NULL) && in.steer == 7);
    r[0] = 0x11;
    assert(!g920_read(&l, r, 9, &in, NULL) && in.steer == 7);

    /* HID++: requests as Linux frames them */
    uint8_t b[HIDPP_MAX];
    const uint8_t page[2] = {0x81, 0x23};
    assert(hidpp_request(&l, b, 0, HIDPP_ROOT_GET_FEATURE, page, 2) == 20);
    assert(!memcmp(b, (uint8_t[]){0x11, 0xff, 0x00, 0x01, 0x81, 0x23, 0}, 7));
    for (int pct = 0; pct <= 100; pct += 5) {
        const unsigned m = 65535u * (unsigned)pct / 100;
        uint8_t p[18], q[18] = {0};
        q[1] = 0x86; /* hidpp_ff_set_autocenter, written the way the kernel does */
        q[8] = q[14] = (uint8_t)(m >> 11);
        q[9] = q[15] = (m >> 3) & 255;
        q[6] = q[16] = (uint8_t)(m >> 9);
        q[7] = q[17] = (m >> 1) & 255;
        ff_condition(p, 0, FF_SPRING, pct);
        assert(!memcmp(p, q, 18));
        assert(hidpp_request(&l, b, 9, FF_DOWNLOAD, p, 18) == 64 && b[0] == 0x12 && !memcmp(b + 4, q, 18));
    }
    g920_layout none = l;
    none.out_very_long = 0;
    assert(hidpp_request(&none, b, 9, FF_DOWNLOAD, b, 18) == 0);

    /* answers */
    const uint8_t *p = NULL;
    uint8_t a[20] = {0x11, 0xff, 0x00, 0x01, 0x09};
    assert(hidpp_answer(a, 20, 0, 1, &p) == 1 && p[0] == 9 && hidpp_answer(a, 20, 9, 1, &p) == 0);
    uint8_t e[20] = {0x11, 0xff, 0xff, 0x09, 0x21, 0x08};
    assert(hidpp_answer(e, 20, 9, 0x21, &p) == -8 && hidpp_answer(e, 20, 9, 0x11, &p) == 0);
    rest(r);
    assert(hidpp_answer(r, 9, 0, 1, &p) == 0);

    puts("g920 ok");
    return 0;
}
