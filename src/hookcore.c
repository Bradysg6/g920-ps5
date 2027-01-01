/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "hookcore.h"

#include <string.h>

static const uint8_t BLOB[] = {
#include "hookblob.inc"
};

/* in the order of the H_ names */
const hook_import_t hook_imports[HOOK_COUNT] = {
    {"scePadOpenExt", 0x4a6c0, 0xb660},
    {"scePadGetExtControllerInformation", 0x4a6c8, 0xb910},
    {"scePadClose", 0x4a6d0, 0x1750},
    {"scePadGetFeatureReport", 0x4a6d8, 0xbc10},
    {"scePadOutputReport", 0x4a6e8, 0xc770},
    {"scePadDeviceClassParseData", 0x4a6f0, 0x73d0},
    {"scePadRead", 0x4a6f8, 0x31b0},
    {"scePadReadState", 0x4a700, 0x31a0},
};

static uint64_t entry(uint64_t wheel, int i) { return wheel + HOOK_CODE_AT + (uint64_t)i * HOOK_ENTRY; }

int hook_check(const hook_io_t *io, uint64_t wheel, uint64_t pad)
{
    static uint8_t now[sizeof(BLOB)], data[sizeof(hook_shared_t)];
    if (io->read(io->ctx, wheel + HOOK_CODE_AT, now, sizeof(now)) != 0 ||
        io->read(io->ctx, wheel + HOOK_DATA_AT, data, sizeof(data)) != 0) {
        io->log("the library cannot be read");
        return -1;
    }
    const int again = !memcmp(now, BLOB, sizeof(BLOB)); /* our own code from an earlier run */
    int used = 0;
    for (size_t i = 0; !again && i < sizeof(now); i++)
        used |= now[i];
    for (size_t i = 0; !again && i < sizeof(data); i++)
        used |= data[i];
    if (used) {
        io->log("the unused space is not empty: another version or another mod");
        return -1;
    }
    for (int i = 0; i < HOOK_COUNT; i++) {
        uint64_t v = 0;
        if (io->read(io->ctx, wheel + hook_imports[i].slot, &v, 8) != 0 ||
            (v != pad + hook_imports[i].target && !(again && v == entry(wheel, i)))) {
            io->log("%s: unexpected address %#llx", hook_imports[i].name, (unsigned long long)v);
            return -1;
        }
    }
    return 0;
}

int hook_remove(const hook_io_t *io, uint64_t wheel, uint64_t pad)
{
    int bad = 0;
    for (int i = 0; i < HOOK_COUNT; i++) {
        const uint64_t v = pad + hook_imports[i].target;
        if (io->write(io->ctx, wheel + hook_imports[i].slot, &v, 8) != 0) {
            io->log("%s: could not be put back", hook_imports[i].name);
            bad++;
        }
    }
    return bad;
}

int hook_install(const hook_io_t *io, uint64_t wheel, uint64_t pad)
{
    static hook_shared_t s;
    if (hook_check(io, wheel, pad) != 0)
        return -1;
    /* leftovers of a stopped payload: back to Sony's functions before the data changes under them */
    if (hook_remove(io, wheel, pad) != 0)
        return -1;
    memset(&s, 0, sizeof(s));
    for (int i = 0; i < HOOK_COUNT; i++)
        s.original[i] = pad + hook_imports[i].target;
    if (io->write(io->ctx, wheel + HOOK_DATA_AT, &s, sizeof(s)) != 0) {
        io->log("data: refused");
        return -1;
    }
    if (io->write(io->ctx, wheel + HOOK_CODE_AT, BLOB, sizeof(BLOB)) != 0) {
        io->log("code: refused");
        return -1;
    }
    for (int i = 0; i < HOOK_COUNT; i++) {
        const uint64_t v = entry(wheel, i);
        if (io->write(io->ctx, wheel + hook_imports[i].slot, &v, 8) != 0) {
            io->log("%s: refused", hook_imports[i].name);
            hook_remove(io, wheel, pad);
            return -1;
        }
    }
    io->log("%d bytes of code and %d functions in place", (int)sizeof(BLOB), HOOK_COUNT);
    return 0;
}
