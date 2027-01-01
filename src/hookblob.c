/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Runs inside the game, in place of eight libScePad functions that Logitech's wheel library calls. While the payload
 * keeps the sample fresh, the library's wheel handle is a connected G29 (046d:c260); otherwise Sony answers as before.
 * The game's code pages cannot be read, only run: no constants, tables or strings may end up in here. */
#include "hookshared.h"

__asm__(".text\n.globl blob_start\nblob_start:\n"
        "jmp h_open\n.balign 8\njmp h_info\n.balign 8\njmp h_close\n.balign 8\njmp h_getfeature\n.balign 8\n"
        "jmp h_output\n.balign 8\njmp h_parse\n.balign 8\njmp h_read\n.balign 8\njmp h_readstate\n.balign 8\n");

#define HOOK __attribute__((used, visibility("hidden")))
#define FRESH (1ll << 33) /* clock ticks: a few seconds */
#define ERR_ARG ((int)0x80920001)

typedef int (*fn4)(int, void *, void *, void *);

static inline hook_shared_t *shared(void)
{
    hook_shared_t *p;
    __asm__("leaq blob_start+%c1(%%rip), %0" : "=r"(p) : "i"(HOOK_DATA_AT - HOOK_CODE_AT));
    return p;
}

static inline uint64_t clock_now(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

static inline void zero(void *p, uint64_t n)
{
    __asm__ volatile("rep stosb" : "+D"(p), "+c"(n) : "a"(0) : "memory");
}

static inline void copy(void *to, const void *from, uint64_t n)
{
    __asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(n) : : "memory");
}

static inline void w16(uint8_t *p, uint32_t v) { *(uint16_t *)p = (uint16_t)v; }
static inline uint32_t r16(const uint8_t *p) { return *(const uint16_t *)p; }
static inline fn4 original(hook_shared_t *s, int i) { return (fn4)s->original[i]; }
static inline void count(hook_shared_t *s, int i) { __atomic_fetch_add(&s->calls[i], 1, __ATOMIC_RELAXED); }

static inline int mine(hook_shared_t *s, int h)
{
    const uint64_t t = __atomic_load_n(&s->now.tsc, __ATOMIC_ACQUIRE);
    return h > 0 && h == __atomic_load_n(&s->handle, __ATOMIC_RELAXED) && t && (int64_t)(clock_now() - t) < FRESH;
}

HOOK int h_open(int user, int type, int index, void *param)
{
    hook_shared_t *s = shared();
    count(s, H_OPEN);
    return ((int (*)(int, int, int, void *))s->original[H_OPEN])(user, type, index, param);
}

HOOK int h_info(int h, uint8_t *out)
{
    hook_shared_t *s = shared();
    count(s, H_INFO);
    int none = 0;
    if (h > 0)
        __atomic_compare_exchange_n(&s->handle, &none, h, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    const int rc = original(s, H_INFO)(h, out, 0, 0);
    if (!out || !mine(s, h))
        return rc;
    zero(out, 0x2b);
    out[0x0b] = 1; /* times connected */
    out[0x0c] = 1; /* connected */
    out[0x10] = 6; /* steering wheel */
    w16(out + 0x1c, 0x046d);
    w16(out + 0x1e, 0xc260);
    w16(out + 0x21, 900); /* degrees, lock to lock */
    return 0;
}

HOOK int h_close(int h)
{
    hook_shared_t *s = shared();
    count(s, H_CLOSE);
    int own = h;
    __atomic_compare_exchange_n(&s->handle, &own, 0, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    return original(s, H_CLOSE)(h, 0, 0, 0);
}

HOOK int h_getfeature(int h, int id, void *buf, uint64_t len)
{
    hook_shared_t *s = shared();
    count(s, H_GETFEATURE);
    if (mine(s, h))
        return ERR_ARG; /* only leads to the direct USB path of newer wheels */
    return ((int (*)(int, int, void *, uint64_t))s->original[H_GETFEATURE])(h, id, buf, len);
}

HOOK int h_output(int h, int type, const void *buf, uint64_t len)
{
    hook_shared_t *s = shared();
    count(s, H_OUTPUT);
    if (!mine(s, h))
        return ((int (*)(int, int, const void *, uint64_t))s->original[H_OUTPUT])(h, type, buf, len);
    if (!buf)
        return ERR_ARG;
    const uint64_t n = __atomic_fetch_add(&s->outputs, 1, __ATOMIC_RELAXED);
    hook_output_t *o = &s->ring[n % HOOK_RING];
    __atomic_store_n(&o->seq, 0, __ATOMIC_SEQ_CST);
    o->type = (uint8_t)type;
    o->len = (uint8_t)(len < 255 ? len : 255);
    zero(o->data, sizeof(o->data));
    copy(o->data, buf, len < sizeof(o->data) ? len : sizeof(o->data));
    __atomic_store_n(&o->seq, (uint32_t)n + 1, __ATOMIC_RELEASE);
    return 0;
}

/* A ScePadData; the last 12 bytes are bytes 43..54 of a G29's own report. */
static inline void fill(hook_shared_t *s, uint8_t *d)
{
    zero(d, 0x78);
    *(uint32_t *)d = s->now.buttons;
    *(uint32_t *)(d + 4) = 0x80808080; /* sticks centred */
    *(uint32_t *)(d + 0x18) = 0x3f800000;
    d[0x4c] = 1; /* connected */
    *(uint64_t *)(d + 0x50) = s->now.tsc >> 11;
    d[0x68] = 1;
    d[0x6b] = 12;
    w16(d + 0x6c, s->now.axis[0]);
    for (int i = 1; i < 4; i++)
        w16(d + 0x6c + 2 * i, ~(uint32_t)s->now.axis[i]);
    d[0x74] = (uint8_t)s->now.gear;
    w16(d + 0x75, 0xffff); /* handbrake released */
}

HOOK int h_read(int h, uint8_t *out, int n)
{
    hook_shared_t *s = shared();
    count(s, H_READ);
    if (!mine(s, h) || !out || n < 1)
        return ((int (*)(int, void *, int))s->original[H_READ])(h, out, n);
    fill(s, out);
    return 1;
}

HOOK int h_readstate(int h, uint8_t *out)
{
    hook_shared_t *s = shared();
    count(s, H_READSTATE);
    if (!mine(s, h) || !out)
        return original(s, H_READSTATE)(h, out, 0, 0);
    fill(s, out);
    return 0;
}

HOOK int h_parse(int h, const uint8_t *d, uint8_t *out)
{
    hook_shared_t *s = shared();
    count(s, H_PARSE);
    if (!mine(s, h) || !d || !out)
        return original(s, H_PARSE)(h, (void *)d, out, 0);
    zero(out, 0x18);
    *(int *)out = 6;
    out[4] = d[0x6b] != 0;
    *(float *)(out + 8) = (float)(((int)r16(d + 0x6c) - 32768) * 450 / 32768);
    w16(out + 0x0c, r16(d + 0x6c));
    for (int i = 1; i < 4; i++)
        w16(out + 0x0c + 2 * i, ~r16(d + 0x6c + 2 * i));
    w16(out + 0x14, ~r16(d + 0x75));
    out[0x16] = d[0x74];
    return 0;
}
