/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Runs the real hook code: build for x86-64 (Rosetta runs it on Apple silicon). With a copy of your
 * game's logiWheel.prx as argument, the game's own code also reads the made-up G29. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <x86intrin.h>

#include "../src/hookcore.h"
#include "../src/wheelmap.h"

static uint8_t *wheel, *pad;
static int writes, refuse_at;

static int rd(void *ctx, uint64_t a, void *b, size_t n) { (void)ctx; memcpy(b, (void *)a, n); return 0; }
static int wr(void *ctx, uint64_t a, const void *b, size_t n)
{
    (void)ctx;
    if (++writes == refuse_at)
        return -1;
    memcpy((void *)a, b, n);
    return 0;
}
static void lg(const char *f, ...) { va_list ap; va_start(ap, f); vprintf(f, ap); va_end(ap); putchar('\n'); }

typedef int (*fn4)(int, const void *, const void *, uint64_t);
static uint64_t slot(int i) { uint64_t v; memcpy(&v, wheel + hook_imports[i].slot, 8); return v; }
static int call(int i, int h, const void *a, const void *b, uint64_t c) { return ((fn4)slot(i))(h, a, b, c); }
static void set_slot(uint32_t at, const void *v) { memcpy(wheel + at, &v, 8); }

static void sony(void)
{
    for (int i = 0; i < HOOK_COUNT; i++) {
        set_slot(hook_imports[i].slot, pad + hook_imports[i].target);
        const uint8_t c[] = {0x8d, 0x87, (uint8_t)i, 1, 0, 0, 0xc3}; /* return handle + 256 + i */
        memcpy(pad + hook_imports[i].target, c, sizeof(c));
    }
    writes = refuse_at = 0;
}
static void reset(void) { memset(wheel, 0, 0x50000); sony(); }
#define SONY(i, h) ((h) + 256 + (i))

int main(int argc, char **argv)
{
    wheel = mmap(NULL, 0x50000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0);
    pad = mmap(NULL, 0x34000, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0);
    assert(wheel != MAP_FAILED && pad != MAP_FAILED);
    const hook_io_t io = {NULL, rd, wr, lg};
    const uint64_t w = (uint64_t)wheel, p = (uint64_t)pad;
    hook_shared_t *s = (hook_shared_t *)(wheel + HOOK_DATA_AT);
    uint8_t info[0x40], data[0x78 + 8], cls[0x20], ff[32];

    reset();
    assert(hook_install(&io, w, p) == 0);
    /* no wheel yet: Sony answers everything */
    for (int i = 0; i < HOOK_COUNT; i++)
        assert(call(i, 50, info, data, 1) == SONY(i, 50) && s->calls[i] == 1);

    s->handle = 0;
    s->now = (hook_sample_t){__rdtsc(), 0x4010, 0x02, {0x1234, 0xffff, 0x8000, 0x0001}};
    memset(info, 0xee, sizeof(info));
    assert(call(H_INFO, 77, info, NULL, 0) == 0 && s->handle == 77);
    assert(info[0xc] == 1 && info[0x10] == 6 && *(uint16_t *)(info + 0x1c) == 0x046d && *(uint16_t *)(info + 0x1e) == 0xc260);
    assert(*(uint16_t *)(info + 0x21) == 900 && info[0x2a] == 0 && info[0x2b] == 0xee);
    assert(call(H_INFO, 78, info, NULL, 0) == SONY(H_INFO, 78)); /* another pad is Sony's */
    assert(call(H_GETFEATURE, 77, NULL, NULL, 0) < 0);

    memset(data, 0xee, sizeof(data));
    assert(call(H_READSTATE, 77, data, NULL, 0) == 0 && data[0x78] == 0xee);
    static const uint8_t g29[12] = {0x34, 0x12, 0, 0, 0xff, 0x7f, 0xfe, 0xff, 0x02, 0xff, 0xff, 0};
    assert(*(uint32_t *)data == 0x4010 && data[0x4c] == 1 && data[0x6b] == 12 && !memcmp(data + 0x6c, g29, 12));
    memset(data, 0, sizeof(data));
    assert(((int (*)(int, void *, int))slot(H_READ))(77, data, 64) == 1 && !memcmp(data + 0x6c, g29, 12));
    assert(call(H_PARSE, 77, data, cls, 0) == 0);
    const uint16_t *u = (const uint16_t *)(cls + 0xc);
    assert(*(int *)cls == 6 && cls[4] == 1 && u[0] == 0x1234 && u[1] == 0xffff && u[2] == 0x8000 && u[3] == 1 && u[4] == 0 &&
           cls[0x16] == 2);
    const float angle = *(float *)(cls + 8);
    assert(angle < -380 && angle > -390);

    for (int i = 0; i < 300; i++) {
        memset(ff, i & 0xff, sizeof(ff));
        assert(((int (*)(int, int, const void *, uint64_t))slot(H_OUTPUT))(77, 0x30, ff, 32) == 0);
    }
    assert(s->outputs == 300 && s->ring[299 % HOOK_RING].seq == 300 && s->ring[299 % HOOK_RING].data[31] == (299 & 0xff) &&
           s->ring[0].type == 0x30 && s->ring[0].len == 32);

    if (argc > 1) { /* GT7's own code: +0x20a70 checks for a wheel, +0x21250 decodes one reading */
        static uint8_t dev[0x100], state[0x40];
        static uint64_t canary = 0x1122334455667788;
        reset();
        FILE *f = fopen(argv[1], "rb");
        assert(f && fread(wheel, 1, 0x50000, f) == 0x50000);
        fclose(f);
        sony();
        set_slot(0x4a3b0, &canary);
        assert(hook_install(&io, w, p) == 0);
        *(int *)(dev + 0x24) = 77;
        dev[0x58] = 1;    /* already connected once, so nothing is created */
        dev[0x57] = 1;
        s->handle = 77;
        wheel_input in = {SRC_BIT(SRC_CROSS) | SRC_BIT(SRC_LEFT_PADDLE), 40000, {65535, 0, 30000}};
        wheel_to_sample(&in, 1u << 12, &s->now);
        s->now.tsc = __rdtsc();
        ((void (*)(void *, int))(wheel + 0x20a70))(dev, 0);
        assert(*(uint16_t *)(dev + 0x68) == 0x046d && *(uint16_t *)(dev + 0x6a) == 0xc260 && dev[0x58] == 1);
        assert(call(H_READSTATE, 77, data, NULL, 0) == 0);
        assert(((uint8_t(*)(void *, void *, void *))(wheel + 0x21250))(dev, data, state) == 1);
        const uint16_t *a = (const uint16_t *)(state + 8);
        printf("game's own decoder: steer %u gas %u brake %u clutch %u gear %u buttons %#x connected %u\n", a[0], a[1], a[2],
               a[3], state[0x12], *(uint32_t *)(state + 0x13), state[0x27]);
        assert(a[0] == 40000 && a[1] == 65535 && a[2] == 0 && a[3] == 30000 && state[0x12] == 2 && state[0x27] == 1);
        assert(*(uint32_t *)(state + 0x13) == 0x4400);
    }

    /* the payload stopped: the wheel disappears by itself */
    s->now.tsc = __rdtsc() - (1ull << 33) - 1;
    assert(call(H_INFO, 77, info, NULL, 0) == SONY(H_INFO, 77) && call(H_READSTATE, 77, data, NULL, 0) == SONY(H_READSTATE, 77));
    /* closing the handle forgets it */
    s->now.tsc = __rdtsc();
    assert(call(H_CLOSE, 77, NULL, NULL, 0) == SONY(H_CLOSE, 77) && s->handle == 0);

    /* a second run over leftovers, then everything back */
    assert(hook_install(&io, w, p) == 0 && s->outputs == 0);
    assert(hook_remove(&io, w, p) == 0);
    for (int i = 0; i < HOOK_COUNT; i++)
        assert(slot(i) == p + hook_imports[i].target);
    assert(hook_install(&io, w, p) == 0 && hook_remove(&io, w, p) == 0);

    for (int at = 1; at <= 2 + 2 * HOOK_COUNT; at++) { /* any refused write leaves the game on Sony's functions */
        reset();
        refuse_at = at;
        assert(hook_install(&io, w, p) == -1);
        for (int i = 0; i < HOOK_COUNT; i++)
            assert(slot(i) == p + hook_imports[i].target);
    }
    reset(); wheel[HOOK_CODE_AT + 9] = 1; assert(hook_install(&io, w, p) == -1 && writes == 0);
    reset(); wheel[HOOK_DATA_AT + 99] = 1; assert(hook_install(&io, w, p) == -1 && writes == 0);
    reset(); wheel[hook_imports[5].slot] ^= 1; assert(hook_install(&io, w, p) == -1 && writes == 0);
    puts("hookcore ok");
    return 0;
}
