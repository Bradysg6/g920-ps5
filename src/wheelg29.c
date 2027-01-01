/* SPDX-License-Identifier: GPL-3.0-or-later */
/* wheelg29 7: Gran Turismo 7 sees the G920 as a Logitech G29: controls and force feedback. It takes the
 * wheel out of Xbox mode by itself.
 * Forces rise from START_GAIN percent to the chosen strength over the first seconds of driving. Hold View and press up or
 * down to change it, or open the settings page this serves (web.c). Both are kept in /data/wheelprobe. It runs until the game closes, the wheel is
 * unplugged or /data/wheelprobe/stop exists. Output: /data/wheelprobe/wheelg29.txt */
#include <ifaddrs.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/mdbg.h>

#include "g920usb.h"
#include "hookcore.h"
#include "probe_common.h"
#include "strength.h"
#include "web.h"
#include "wheelmap.h"

typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    char title_id[14];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

#define TITLE "PPSA01317"
#define START_GAIN 40
#define RISE_MS 6000 /* time with a steering force, not menus */
#define SILENT_MS 1000  /* the game stopped asking for the wheel: suspended or stuck */
#define MAX_LINES 3000

static pid_t find_game(void)
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t len = 0;
    if (sysctl(mib, 4, NULL, &len, NULL, 0) != 0 || !len)
        return -1;
    len += len / 4;
    uint8_t *b = malloc(len);
    pid_t found = -1;
    if (b && sysctl(mib, 4, b, &len, NULL, 0) == 0)
        for (size_t off = 0; off + sizeof(int) <= len;) {
            const struct kinfo_proc *p = (const struct kinfo_proc *)(b + off);
            if (p->ki_structsize <= 0)
                break;
            off += (size_t)p->ki_structsize;
            app_info_t info;
            memset(&info, 0, sizeof(info));
            uint32_t h = 0;
            if (p->ki_pid > 1 && p->ki_pid != getpid() && sceKernelGetAppInfo(p->ki_pid, &info) == 0 &&
                !strncmp(info.title_id, TITLE, 9) && kernel_dynlib_handle(p->ki_pid, "logiWheel.prx", &h) == 0)
                found = p->ki_pid;
        }
    free(b);
    return found;
}

static uint64_t module_base(pid_t pid, const char *name)
{
    uint32_t h = 0;
    return kernel_dynlib_handle(pid, name, &h) == 0 ? (uint64_t)kernel_dynlib_mapbase_addr(pid, h) : 0;
}

static int game_read(void *ctx, uint64_t addr, void *buf, size_t len)
{
    return mdbg_copyout(*(pid_t *)ctx, (intptr_t)addr, buf, len);
}

/* mdbg_copyin is refused on 14.42; this way works (wheelhook, 29 December 2026) */
static int game_write(void *ctx, uint64_t addr, const void *buf, size_t len)
{
    static uint8_t back[0x2000];
    const pid_t pid = *(pid_t *)ctx;
    if (len > sizeof(back))
        return -1;
    (void)kernel_proc_copyin(pid, buf, (intptr_t)addr, len);
    return mdbg_copyout(pid, (intptr_t)addr, back, len) == 0 && !memcmp(back, buf, len) ? 0 : -1;
}

static void hook_log(const char *fmt, ...)
{
    char s[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof(s), fmt, ap);
    va_end(ap);
    probe_log("  %s\n", s);
}

static uint64_t clock_now(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

/* Runs every new packet through the translator. Returns packets taken, or -1 if the game cannot be read.
 * *asks = how often the library has asked for the wheel. */
static int take_outputs(pid_t pid, uint64_t shared, classic_state *c, uint64_t *next, uint64_t *lost, uint64_t *asks)
{
    static hook_output_t ring[HOOK_RING];
    static unsigned lines;
    struct {
        uint64_t original[HOOK_COUNT], calls[HOOK_COUNT];
        int32_t handle;
        uint32_t reserved;
        hook_sample_t now;
        uint64_t outputs;
    } head;
    _Static_assert(sizeof(head) == offsetof(hook_shared_t, ring), "head of hook_shared_t");
    if (mdbg_copyout(pid, (intptr_t)shared, &head, sizeof(head)) != 0 || head.outputs < *next)
        return -1; /* a counter that goes back: the game is closing */
    *asks = head.calls[H_INFO];
    const uint64_t end = head.outputs;
    if (end == *next)
        return 0;
    if (mdbg_copyout(pid, (intptr_t)(shared + offsetof(hook_shared_t, ring)), ring, sizeof(ring)) != 0)
        return -1;
    int taken = 0;
    if (end - *next > HOOK_RING) {
        *lost += end - *next - HOOK_RING;
        *next = end - HOOK_RING;
    }
    for (; *next < end; (*next)++) {
        const hook_output_t *o = &ring[*next % HOOK_RING];
        if (o->seq < (uint32_t)*next + 1)
            break; /* still being written */
        if (o->seq > (uint32_t)*next + 1) {
            (*lost)++;
            continue;
        }
        taken++;
        const int known = o->type == 0x30 && o->data[0] == 0x30 && classic_packet(c, o->data + 1, 28);
        const int common = o->data[1] == 0x11 || o->data[1] == 0x13 || o->data[1] == 0xf8;
        if ((!known || !common) && lines < MAX_LINES) {
            char hex[100];
            probe_hex(hex, sizeof(hex), o->data, sizeof(o->data));
            probe_log_quiet("%s %llu type %02x len %u: %s\n", known ? "command" : "NOT UNDERSTOOD",
                            (unsigned long long)*next, o->type, o->len, hex);
            lines++;
        }
    }
    return taken;
}

/* the forces have no time limit in the wheel, so a crash here must not leave one on */
static void crashed(int sig)
{
    signal(sig, SIG_DFL);
    g920usb_panic();
    _exit(128 + sig);
}

/* This console's address on the home network, or "". */
static void own_address(char *out, size_t cap)
{
    struct ifaddrs *all = NULL;
    out[0] = 0;
    if (getifaddrs(&all) != 0)
        return;
    for (const struct ifaddrs *i = all; i && !out[0]; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
            continue;
        struct sockaddr_in sa;
        memcpy(&sa, i->ifa_addr, sizeof(sa));
        const uint8_t *ip = (const uint8_t *)&sa.sin_addr;
        if (ip[0] != 0 && ip[0] != 127)
            snprintf(out, cap, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    }
    freeifaddrs(all);
}

static web_shared g_web;

static int16_t percent10(int level) { return (int16_t)((level > 32767 ? 32767 : level < -32767 ? -32767 : level) * 1000 / 32767); }

int main(void)
{
    static const int fatal[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTERM, SIGINT, SIGHUP};
    for (unsigned i = 0; i < sizeof(fatal) / sizeof(fatal[0]); i++)
        signal(fatal[i], crashed);
    signal(SIGPIPE, SIG_IGN); /* a phone that hangs up */
    probe_log_open("wheelg29.txt");
    probe_notify("wheelg29 7 started (with force feedback)");
    probe_raise_rights();
    pid_t pid = find_game();
    if (pid <= 0) {
        probe_notify("wheelg29: Gran Turismo 7 is not running. Open it and send this again");
        return 1;
    }
    const uint64_t wheel = module_base(pid, "logiWheel.prx"), pad = module_base(pid, "libScePad.sprx");
    const uint64_t shared = wheel + HOOK_DATA_AT;
    probe_log("firmware %#x, game pid %d, logiWheel %#llx, libScePad %#llx\n", kernel_get_fw_version(), (int)pid,
              (unsigned long long)wheel, (unsigned long long)pad);
    const hook_io_t io = {&pid, game_read, game_write, hook_log};
    if (!wheel || !pad || hook_check(&io, wheel, pad) != 0) {
        probe_notify("wheelg29: this game version looks different. Nothing was changed");
        return 1;
    }
    probe_notify("wheelg29: taking over the G920. Hands off the wheel for a moment");
    int rc = g920usb_open();
    if (rc == G920USB_XBOX) {
        probe_notify("wheelg29: switching the G920 out of Xbox mode. It will turn by itself, so hands off for 15 seconds");
        rc = g920usb_switch();
        if (rc == 0 && find_game() != pid) {
            probe_notify("wheelg29: the game closed. Open it and send this again");
            return 1;
        }
        if (rc == 0)
            rc = g920usb_open();
    }
    if (rc) {
        probe_notify(rc == G920USB_NONE   ? "wheelg29: no G920 found"
                     : rc == G920USB_XBOX ? "wheelg29: the G920 stayed in Xbox mode. Unplug it, plug it in and send this again"
                                          : "wheelg29: the G920 did not answer (error %d)",
                     -rc);
        return 1;
    }
    if (hook_install(&io, wheel, pad) != 0) {
        g920usb_close();
        probe_notify("wheelg29: the PS5 refused a change. See wheelg29.txt");
        return 1;
    }
    const int page = web_start(&g_web, PROBE_DIR, WEB_PORT);
    char ip[20];
    own_address(ip, sizeof(ip));
    strength_t st = {g_web.t.strength, 0, 0};
    if (page == 0 && ip[0])
        probe_notify("wheelg29: connected as a G29. Settings: http://%s:%d", ip, WEB_PORT);
    else
        probe_notify("wheelg29: connected as a G29. No settings page (error %d)", -page);

    wheel_input in = {0, 32768, {0, 0, 0}};
    uint32_t raw = 0;
    hook_sample_t s;
    memset(&s, 0, sizeof(s));
    const char *why;
    static classic_state c;
    uint64_t next = 0, lost = 0, total = 0, sent = 0, told = probe_ms(), checked = told, before = told;
    uint64_t asks = 0, asked = 0, alive = told, driving = 0, sampled = 0, noted = 0;
    unsigned spread[11] = {0};
    unsigned loops = 0;
    int game = 1, rise = START_GAIN, strongest = 0, silent = 0;
    static classic_state to_wheel;
    static tuning_filter filter;
    tuning tn = g_web.t;
    unsigned seen_version = 0;
    for (;;) {
        const uint64_t now = probe_ms();
        const int fresh = g920usb_poll(&in, &raw);
        if (fresh < 0) {
            why = "the wheel went away";
            break;
        }
        if (fresh || now - sent >= 4) {
            wheel_to_sample(&in, raw, &s);
            const int turned = strength_buttons(&st, &s.buttons);
            pthread_mutex_lock(&g_web.lock);
            if (turned) {
                g_web.t.strength = st.percent;
                g_web.version++;
            }
            tn = g_web.t;
            const int stopped = g_web.stopped;
            const unsigned version = g_web.version;
            pthread_mutex_unlock(&g_web.lock);
            st.percent = tn.strength;
            if (turned)
                probe_notify("Force feedback strength %d%%", tn.strength);
            uint16_t raw_pedals[3];
            for (int i = 0; i < 3; i++) {
                raw_pedals[i] = s.axis[1 + i];
                s.axis[1 + i] = tuning_pedal(&tn, i, raw_pedals[i]);
            }
            s.tsc = clock_now();
            const int got = kernel_proc_copyin(pid, &s, (intptr_t)(shared + offsetof(hook_shared_t, now)), sizeof(s)) != 0
                                ? -1
                                : take_outputs(pid, shared, &c, &next, &lost, &asks);
            if (got < 0) {
                why = "the game closed";
                game = 0;
                break;
            }
            sent = now;
            loops++;
            total += (uint64_t)got;
            if (asks != asked) {
                asked = asks;
                alive = now;
            }
            const int quiet = now - alive > SILENT_MS;
            if (quiet != silent)
                probe_log(quiet ? "the game stopped asking for the wheel: forces off\n" : "the game is back: forces on\n");
            silent = quiet;
            int level = 0;
            for (int i = 0; i < 4; i++)
                if (c.ch[i * CK_KINDS].on)
                    level += abs(c.ch[i * CK_KINDS].level);
            strongest = level > strongest ? level : strongest;
            if (level && !quiet) {
                driving += now - before;
                spread[level >= 32767 ? 10 : level * 10 / 32767]++;
            }
            before = now;
            /* the first seconds of driving start gently */
            rise = driving >= RISE_MS ? 100 : START_GAIN + (100 - START_GAIN) * (int)driving / RISE_MS;
            tuning_apply(&tn, &c, rise, now, &filter, &to_wheel);
            g920usb_forces(&to_wheel, quiet || stopped ? 0 : 100);
            g920usb_range(tn.range);
            if (now - sampled >= 16) { /* for the page */
                int out = 0;
                for (int i = 0; i < 4; i++)
                    if (to_wheel.ch[i * CK_KINDS].on)
                        out += to_wheel.ch[i * CK_KINDS].level;
                int in_level = 0;
                for (int i = 0; i < 4; i++)
                    if (c.ch[i * CK_KINDS].on)
                        in_level += c.ch[i * CK_KINDS].level;
                sampled = now;
                pthread_mutex_lock(&g_web.lock);
                g_web.playing = !quiet;
                g_web.steer = in.steer;
                g_web.buttons = s.buttons;
                g_web.gear = s.gear;
                for (int i = 0; i < 3; i++) {
                    g_web.raw[i] = raw_pedals[i];
                    g_web.out[i] = s.axis[1 + i];
                }
                g_web.asked[g_web.forces % WEB_FORCES] = percent10(in_level);
                g_web.sent[g_web.forces % WEB_FORCES] = quiet || stopped ? 0 : percent10(out);
                g_web.forces++;
                pthread_mutex_unlock(&g_web.lock);
            }
            if (version != seen_version && now - noted >= 5000) { /* seldom: writing the log holds up the steering */
                char line[400];
                tuning_format(&tn, line, sizeof(line));
                for (char *p = line; *p; p++)
                    *p = *p == '\n' ? ' ' : *p;
                probe_log("settings%s: %s\n", stopped ? " (forces stopped)" : "", line);
                seen_version = version;
                noted = now;
            }
        }
        if (now - checked >= 2000) {
            checked = now;
            if (find_game() != pid) {
                why = "the game closed";
                game = 0;
                break;
            }
            if (probe_stop_requested()) {
                why = "stop file found";
                break;
            }
        }
        if (now - told >= 15000) {
            const g920usb_stats u = g920usb_take_stats();
            probe_log("%u updates a second | commands %llu missed %llu not understood %u | strongest %d%%, strength %d%% | wheel: "
                      "sent %u answered %u refused %u lost %u restarted %u slowest %u ms\n",
                      loops / (unsigned)((now - told) / 1000), (unsigned long long)total, (unsigned long long)lost, c.unknown,
                      strongest * 100 / 32767, tn.strength * rise / 100, u.sent, u.answered, u.refused, u.lost, u.restarted, u.slowest_ms);
            unsigned n = 0;
            for (int i = 0; i < 11; i++)
                n += spread[i];
            if (n) {
                char t[100];
                int at = 0;
                for (int i = 0; i < 11; i++)
                    at += snprintf(t + at, sizeof(t) - (size_t)at, " %u", spread[i] * 100 / n);
                probe_log("  share of time by force asked, 0-10%% .. 90-100%%, full:%s\n", t);
            }
            memset(spread, 0, sizeof(spread));
            told = now;
            loops = 0;
            strongest = 0;
        }
        usleep(500);
    }
    g920usb_close(); /* forces off first */
    int bad = 0;
    if (game) {
        s.tsc = 0; /* the G29 is unplugged */
        (void)kernel_proc_copyin(pid, &s, (intptr_t)(shared + offsetof(hook_shared_t, now)), sizeof(s));
        sleep(1);
        bad = hook_remove(&io, wheel, pad);
    }
    web_stop();
    probe_log("force feedback packets: %llu, missed %llu\n", (unsigned long long)total, (unsigned long long)lost);
    probe_notify("wheelg29 done: %s. %llu force feedback commands%s", why, (unsigned long long)total,
                 bad ? ". Close the game to clear what is left" : "");
    return bad != 0;
}
