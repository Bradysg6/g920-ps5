/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Runs g920usb against a made-up G920 that answers HID++. */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <dev/usb/usb.h>
#include <dev/usb/usb_endian.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbhid.h>

static const uint8_t DESC[] = {
    0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x01,
    0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3b, 0x01, 0x65, 0x14, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0x65, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x13, 0x25, 0x01, 0x75, 0x01, 0x95, 0x13, 0x81, 0x02,
    0x95, 0x01, 0x81, 0x03,
    0x05, 0x01, 0x09, 0x30, 0x27, 0xff, 0xff, 0x00, 0x00, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02,
    0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x03, 0x81, 0x02, 0xc0,
    0x06, 0x43, 0xff, 0x0a, 0x02, 0x06, 0xa1, 0x01, 0x85, 0x11, 0x75, 0x08, 0x95, 0x13, 0x15, 0x00, 0x26, 0xff, 0x00,
    0x09, 0x02, 0x81, 0x00, 0x09, 0x02, 0x91, 0x00, 0xc0,
    0x0a, 0x04, 0x06, 0xa1, 0x01, 0x85, 0x12, 0x95, 0x3f, 0x09, 0x04, 0x81, 0x00, 0x09, 0x04, 0x91, 0x00, 0xc0,
};
static int mode = 0xc262, driver = 1, opened, chans, inited, bad_calls, reading, out_done, no_ff, resets, effects, untimed, centre_off, slots, downloads, timed, drop, busy;
static uint8_t params[18];
static struct usb_fs_endpoint *kep;
static uint8_t reply[64];
static int reply_len;
static unsigned long long clock_ms;
static char last[256];

static unsigned long long back_at; /* the wheel is away until then */
static int stubborn, switches;
static int m_access(const char *p, int f) { (void)f; return clock_ms < back_at || strcmp(p, "/dev/ugen1.2") ? -1 : 0; }
static int m_open(const char *p, int f) { (void)p; (void)f; opened++; return 7; }
static int m_close(int fd) { (void)fd; opened--; return 0; }
static unsigned m_sleep(unsigned s) { clock_ms += s * 1000; return 0; }
static int m_usleep(unsigned u) { clock_ms += u / 1000 + 1; return 0; }

static unsigned long long began[256];
static unsigned life[256];
static int strength[256], plays, queries, aperture, ranges;
static int playing(int i) { return began[i] && (!life[i] || clock_ms - began[i] < life[i]); }
static int felt(int i) { return playing(i) ? strength[i] : 0; }

static void answer(const uint8_t *b, size_t n)
{
    if ((b[0] != 0x11 || n != 20) && (b[0] != 0x12 || n != 64)) bad_calls++;
    memset(reply, 0, sizeof(reply));
    memcpy(reply, b, 4);
    reply_len = (int)n;
    if (b[2] == 0) reply[4] = no_ff ? 0 : 9;
    else if (b[2] != 9) bad_calls++;
    else if (b[3] == 0x11) resets++;
    else if (b[3] == 0x21 && drop) { drop--; reply_len = 0; }
    else if (b[3] == 0x21 && busy) { busy--; reply[2] = 0xff; reply[3] = b[2]; reply[4] = b[3]; reply[5] = 8; }
    else if (b[3] == 0x61) { aperture = b[4] << 8 | b[5]; ranges++; }
    else if (b[3] == 0x31) { /* effect state: 0 asks, 2 plays */
        if (b[5] == 2) { began[b[4]] = clock_ms; plays++; }
        reply[4] = b[4]; reply[5] = b[5] ? b[5] : playing(b[4]) ? 2 : 1;
        queries += !b[5];
    }
    else if (b[3] == 0x21) { reply[4] = b[4] ? b[4] : (uint8_t)++slots; downloads++;
        if (!b[4]) began[slots] = clock_ms; /* a change does not start the effect again */
        life[reply[4]] = (unsigned)(b[6] << 8 | b[7]); strength[reply[4]] = (int16_t)(b[10] << 8 | b[11]); memcpy(params, b + 4, 18); if (b[6] == (1500 >> 8)) timed++; if (b[5] == 0x86 && !b[10] && !b[11] && !b[12] && !b[13]) { centre_off++; return; } effects++; if (b[6] != 1500 >> 8 || b[7] != (1500 & 255)) untimed++; }
}
static int m_ioctl(int fd, unsigned long r, void *a)
{
    if (fd != 7 || opened != 1) bad_calls++;
    if (clock_ms < back_at) { if (r == USB_FS_UNINIT) inited = chans = 0; else if (r != USB_FS_CLOSE) bad_calls++; errno = ENOTTY; return -1; }
    switch (r) {
    case USB_GET_DEVICE_DESC: {
        struct usb_device_descriptor *d = a;
        USETW(d->idVendor, 0x046d);
        USETW(d->idProduct, mode);
        return 0;
    }
    case USB_DO_REQUEST: {
        struct usb_ctl_request *q = a;
        memcpy(q->ucr_data, DESC, sizeof(DESC));
        q->ucr_actlen = sizeof(DESC);
        return 0;
    }
    case USB_IFACE_DRIVER_ACTIVE: if (driver) return 0; errno = ENXIO; return -1;
    case USB_IFACE_DRIVER_DETACH: driver = 0; return 0;
    case USB_FS_INIT: if (driver && mode != 0xc261) bad_calls++; kep = ((struct usb_fs_init *)a)->pEndpoints; inited = 1; return 0;
    case USB_FS_OPEN: {
        struct usb_fs_open *o = a;
        if (o->ep_no != (o->ep_index || mode == 0xc261 ? 0x01 : 0x81)) bad_calls++;
        chans |= 1 << o->ep_index;
        return 0;
    }
    case USB_FS_START:
        if (mode == 0xc261) {
            const uint8_t want[] = {0x0f, 0x00, 0x01, 0x01, 0x42};
            if (kep[0].pLength[0] != sizeof(want) || memcmp(kep[0].ppBuffer[0], want, sizeof(want))) bad_calls++;
            switches++;
            return 0;
        }
        if (((struct usb_fs_start *)a)->ep_index) {
            if (out_done) bad_calls++; /* sent over a packet still going out */
            answer(kep[1].ppBuffer[0], kep[1].pLength[0]);
            out_done = 1;
        } else {
            if (reading) bad_calls++;
            reading = 1;
        }
        return 0;
    case USB_FS_COMPLETE: {
        static unsigned k;
        struct usb_fs_complete *c = a;
        if (mode == 0xc261) {
            if (!stubborn) { mode = 0xc262; driver = 1; back_at = clock_ms + 2500; }
            kep[0].status = 0;
            return 0;
        }
        if (out_done) { out_done = 0; kep[1].status = 0; c->ep_index = 1; return 0; }
        if (!reading || k++ % 3) { errno = EBUSY; return -1; }
        c->ep_index = 0;
        kep[0].status = 0;
        reading = 0;
        if (reply_len) {
            memcpy(kep[0].ppBuffer[0], reply, (size_t)reply_len);
            kep[0].pLength[0] = (uint32_t)reply_len;
            reply_len = 0;
        } else {
            const uint8_t v[9] = {1, 0x08, 0, 0, (uint8_t)k, (uint8_t)(k >> 4), 0xff, 0xff, 0xff};
            memcpy(kep[0].ppBuffer[0], v, 9);
            kep[0].pLength[0] = 9;
        }
        return 0;
    }
    case USB_FS_CLOSE: chans &= ~(1 << ((struct usb_fs_close *)a)->ep_index); reading = 0; return 0;
    case USB_FS_UNINIT: inited = 0; return 0;
    }
    bad_calls++;
    return -1;
}
#define access m_access
#define open m_open
#define close m_close
#define sleep m_sleep
#define usleep m_usleep
#define sync() ((void)0)
#define ioctl m_ioctl
#include "../src/g920usb.c"

void probe_log_open(const char *n) { (void)n; }
void probe_log(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
void probe_log_quiet(const char *f, ...) { (void)f; }
void probe_notify(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(last, sizeof(last), f, a); va_end(a); puts(last); }
void probe_raise_rights(void) {}
uint64_t probe_ms(void) { return clock_ms; }
void probe_hex(char *o, size_t c, const uint8_t *b, size_t n) { (void)b; (void)n; snprintf(o, c, "hex"); }

int main(void)
{
    int bad = 0;
    wheel_input in;
    uint32_t raw;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); bad = 1; } } while (0)
#define CLEAN() CHECK(!opened && !chans && !inited && !bad_calls)
    CHECK(g920usb_open() == 0 && centre_off == 1 && resets == 1 && !effects);
    int fresh = 0;
    for (int i = 0; i < 100; i++) {
        const int n = g920usb_poll(&in, &raw);
        CHECK(n >= 0);
        fresh += n;
    }
    CHECK(fresh > 10 && in.steer && !in.pedal[0] && !raw);
    classic_state s;
    memset(&s, 0, sizeof(s));
#define RUN(ms) do { for (int i_ = 0; i_ < (ms); i_++) { m_usleep(500); CHECK(g920usb_poll(&in, &raw) >= 0); } } while (0)
#define LEVEL ((int16_t)(params[6] << 8 | params[7]))
    static const uint8_t left[7] = {0x11, 0x08, 0xc0, 0x80}, right[7] = {0x11, 0x08, 0x40, 0x80}, stop[7] = {0x13};
    downloads = 0;
    classic_packet(&s, stop, 7);
    g920usb_forces(&s, 50);
    RUN(50);
    CHECK(downloads == 0); /* nothing to stop */
    classic_packet(&s, left, 7);
    g920usb_forces(&s, 50);
    RUN(50);
    const int id = params[0];
    CHECK(downloads == 1 && LEVEL == 64 * 32767 / 127 / 2 && id == 0);
    classic_packet(&s, right, 7);
    g920usb_forces(&s, 100);
    RUN(50);
    CHECK(downloads == 2 && LEVEL < -16000 && params[0] == slots); /* the same effect, changed */
    const int slot = slots;
    RUN(5000);
    CHECK(felt(slot) < -16000); /* still felt long after it began */
    CHECK(downloads == 2 && queries >= 9 && !plays); /* asked now and then, not sent again */
    began[slot] = 0; /* the wheel stops it for a reason of its own */
    CHECK(felt(slot) == 0);
    RUN(700);
    CHECK(felt(slot) < -16000 && plays == 1);
    drop = 1; busy = 1; /* a lost answer, then a busy wheel */
    classic_packet(&s, left, 7);
    g920usb_forces(&s, 100);
    RUN(400);
    CHECK(LEVEL > 16000 && !drop && !busy);
    classic_packet(&s, stop, 7);
    g920usb_forces(&s, 100);
    RUN(50);
    CHECK(LEVEL == 0);
    downloads = 0;
    RUN(3000);
    CHECK(downloads == 0 && felt(slot) == 0);
    const int before = plays + queries;
    drop = 0;
    g920usb_range(540);
    RUN(50);
    CHECK(aperture == 540 && ranges == 2 && plays + queries == before);
    const g920usb_stats u = g920usb_take_stats();
    CHECK(u.lost == 1 && u.refused == 1 && u.sent == u.answered + 2 && u.restarted == 1);
    classic_packet(&s, left, 7);
    g920usb_forces(&s, 100);
    CHECK(g920usb_poll(&in, &raw) >= 0);
    g920usb_panic(); /* with a request still on its way */
    CHECK(resets == 2);
    g920usb_close();
    CHECK(aperture == 900); /* left as the console expects it */
    CHECK(resets == 2); /* the emergency stop's own answer confirms the reset */
    CLEAN();
    driver = 1; no_ff = 1;
    CHECK(g920usb_open() == -ENOENT);
    CLEAN();
    mode = 0xc261;
    CHECK(g920usb_open() == G920USB_XBOX);
    CLEAN();
    no_ff = 0; stubborn = 1;
    CHECK(g920usb_switch() == -ETIMEDOUT && switches == 1); /* it never changes */
    CLEAN();
    stubborn = 0;
    CHECK(g920usb_switch() == 0 && switches == 2 && mode == 0xc262);
    CLEAN();
    CHECK(g920usb_open() == 0 && !driver); /* and then works as usual */
    g920usb_close();
    CLEAN();
    CHECK(g920usb_switch() == 0 && switches == 2); /* already out: nothing is sent */
    CLEAN();
    puts(bad ? "g920usb: FAILED" : "g920usb ok");
    return bad;
}
