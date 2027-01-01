/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "g920usb.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <dev/usb/usb.h>
#include <dev/usb/usb_endian.h>
#include <dev/usb/usb_ioctl.h>
#include <dev/usb/usbdi.h>
#include <dev/usb/usbhid.h>

#include "probe_common.h"

enum { IN, OUT };
#define EP_IN_NO 0x81 /* both from the wheel's own description (wheelswitch) */
#define EP_OUT_NO 0x01

static int g_fd = -1, g_tx_busy;
static g920_layout g_l;
static uint8_t g_data[2][64];
static void *g_frame[2][1] = {{g_data[IN]}, {g_data[OUT]}};
static uint32_t g_len[2][1];
static struct usb_fs_endpoint g_ep[2];
static wheel_input g_now;
static uint32_t g_raw;

static void range_bytes(uint8_t p[2], int degrees)
{
    degrees = degrees < 180 ? 180 : degrees > 900 ? 900 : degrees;
    p[0] = (uint8_t)(degrees >> 8);
    p[1] = (uint8_t)degrees;
}

static int find(int flags, uint16_t *pid)
{
    for (int bus = 0; bus <= 7; bus++)
        for (int addr = 1; addr <= 20; addr++) {
            char path[24];
            snprintf(path, sizeof(path), "/dev/ugen%d.%d", bus, addr);
            if (access(path, F_OK) != 0)
                continue;
            const int fd = open(path, flags | O_NONBLOCK);
            if (fd < 0)
                continue;
            struct usb_device_descriptor dd;
            memset(&dd, 0, sizeof(dd));
            if (ioctl(fd, USB_GET_DEVICE_DESC, &dd) == 0 && UGETW(dd.idVendor) == G920_VID &&
                (UGETW(dd.idProduct) == G920_PID_XBOX || UGETW(dd.idProduct) == G920_PID_HID)) {
                *pid = UGETW(dd.idProduct);
                probe_log("G920 at %s, %04x:%04x\n", path, G920_VID, *pid);
                return fd;
            }
            close(fd);
        }
    return -1;
}

static int start(int i)
{
    g_ep[i].status = -1;
    struct usb_fs_start s;
    memset(&s, 0, sizeof(s));
    s.ep_index = (uint8_t)i;
    return ioctl(g_fd, USB_FS_START, &s) == 0 ? 0 : -errno;
}

static int start_read(void)
{
    g_len[IN][0] = sizeof(g_data[IN]);
    return start(IN);
}

static int open_endpoints(void)
{
    memset(g_ep, 0, sizeof(g_ep));
    for (int i = 0; i < 2; i++) {
        g_ep[i].ppBuffer = g_frame[i];
        g_ep[i].pLength = g_len[i];
        g_ep[i].nFrames = 1;
        g_ep[i].flags = USB_FS_FLAG_SINGLE_SHORT_OK;
    }
    g_ep[IN].timeout = USB_FS_TIMEOUT_NONE;
    g_ep[OUT].timeout = 500;
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = g_ep;
    init.ep_index_max = 2;
    if (ioctl(g_fd, USB_FS_INIT, &init) != 0)
        return -errno;
    for (int i = 0; i < 2; i++) {
        struct usb_fs_open o;
        memset(&o, 0, sizeof(o));
        o.max_bufsize = 64;
        o.max_frames = 1;
        o.ep_index = (uint8_t)i;
        o.ep_no = i == IN ? EP_IN_NO : EP_OUT_NO;
        if (ioctl(g_fd, USB_FS_OPEN, &o) != 0)
            return -errno;
    }
    return start_read();
}

/* The next report into r (64 bytes): its length, 0 = none yet, < 0 = error. Keeps g_now up to date. */
static int poll_wheel(uint8_t r[64])
{
    static int errors;
    for (;;) {
        struct usb_fs_complete c;
        memset(&c, 0, sizeof(c));
        if (ioctl(g_fd, USB_FS_COMPLETE, &c) != 0)
            return errno == EBUSY || errno == EINTR ? 0 : -errno;
        const int i = c.ep_index == OUT ? OUT : IN, st = g_ep[i].status;
        g_ep[i].flags = USB_FS_FLAG_SINGLE_SHORT_OK | (st ? USB_FS_FLAG_CLEAR_STALL : 0);
        if (i == OUT) {
            g_tx_busy = 0;
            if (st)
                probe_log("send failed, USB status %d\n", st);
            continue;
        }
        if (st && ++errors > 20)
            return -EIO;
        const int n = st ? 0 : (int)(g_len[IN][0] < 64 ? g_len[IN][0] : 64);
        memcpy(r, g_data[IN], 64);
        const int rc = start_read();
        if (rc)
            return rc;
        if (n) {
            errors = 0;
            (void)g920_read(&g_l, r, (size_t)n, &g_now, &g_raw);
            return n;
        }
    }
}

/* A HID++ request and its answer (up to 4 parameters): 0, or < 0. */
static int ask(const char *what, uint8_t feature, uint8_t func, const uint8_t *params, size_t n, uint8_t answer[4])
{
    uint8_t b[HIDPP_MAX], r[64];
    const size_t len = hidpp_request(&g_l, b, feature, func, params, n);
    int rc = len ? -ETIMEDOUT : -EMSGSIZE;
    for (int attempt = 0; len && attempt < 3; attempt++) {
        int sent = 0;
        const uint64_t end = probe_ms() + 700;
        rc = -ETIMEDOUT;
        while (probe_ms() < end) {
            if (!sent && !g_tx_busy) {
                memcpy(g_data[OUT], b, len);
                g_len[OUT][0] = (uint32_t)len;
                if ((rc = start(OUT)) != 0)
                    goto out;
                rc = -ETIMEDOUT;
                g_tx_busy = sent = 1;
            }
            const int got = poll_wheel(r);
            if (got < 0) {
                rc = got;
                goto out;
            }
            const uint8_t *p = NULL;
            const int a = got ? hidpp_answer(r, (size_t)got, feature, func, &p) : 0;
            if (a > 0) {
                for (int i = 0; answer && i < 4; i++)
                    answer[i] = 4 + i < got ? p[i] : 0;
                rc = 0;
                goto out;
            }
            if (a < 0) {
                rc = a;
                break;
            }
            if (!got)
                usleep(1000);
        }
        if (rc != -8 && rc != -ETIMEDOUT) /* 8 = busy */
            break;
        usleep(200000);
    }
out:
    probe_log("%s: %d\n", what, rc);
    return rc;
}

static uint8_t g_feature;
static int g_endpoints;

/* Turns off the centring spring the wheel starts with, which fights the driver: a reset, then a spring of no strength
 * (Linux's g920_ff_set_autocenter does this "to get wheel in usable state"). */
static int prepare(void)
{
    static const uint8_t page[2] = {HIDPP_FF_PAGE >> 8, HIDPP_FF_PAGE & 0xff}, gain[4] = {0xff, 0xff, 0, 0};
    uint8_t a[4] = {0}, range[2], p[FF_CONDITION_LEN];
    int rc = ask("find force feedback", 0, HIDPP_ROOT_GET_FEATURE, page, 2, a);
    if (rc == 0 && !a[0])
        rc = -ENOENT;
    if (rc)
        return rc;
    const uint8_t feature = a[0];
    if ((rc = ask("force info", feature, FF_GET_INFO, NULL, 0, a)) != 0)
        return rc;
    probe_log("force feedback: feature index %d, %d effect slots\n", feature, a[0]);
    range_bytes(range, 900);
    if ((rc = ask("reset", feature, FF_RESET_ALL, NULL, 0, NULL)) != 0 ||
        (rc = ask("range", feature, FF_SET_APERTURE, range, 2, NULL)) != 0 ||
        (rc = ask("gain", feature, FF_SET_GAINS, gain, 4, NULL)) != 0)
        return rc;
    if (ask("read gain", feature, FF_GET_GAINS, NULL, 0, a) == 0)
        probe_log("the wheel's own gain: %d of 65535, boost %d\n", a[0] << 8 | a[1], a[2] << 8 | a[3]);
    if (ask("read range", feature, FF_GET_APERTURE, NULL, 0, a) == 0)
        probe_log("the wheel's range: %d degrees\n", a[0] << 8 | a[1]);
    ff_condition(p, 0, FF_SPRING, 0);
    g_feature = feature;
    return ask("centring off", feature, FF_DOWNLOAD, p, sizeof(p), a);
}

/* The steps and waits of wheelswitch, which worked on a console. */
static int send_switch(int fd)
{
    static uint8_t data[64];
    static void *frame[1] = {data};
    static uint32_t length[1];
    static struct usb_fs_endpoint ep; /* the kernel writes to these: they must outlive the transfer */
    memset(&ep, 0, sizeof(ep));
    ep.ppBuffer = frame;
    ep.pLength = length;
    ep.nFrames = 1;
    ep.flags = USB_FS_FLAG_SINGLE_SHORT_OK;
    ep.timeout = 500;
    ep.status = -1;
    struct usb_fs_init init;
    memset(&init, 0, sizeof(init));
    init.pEndpoints = &ep;
    init.ep_index_max = 1;
    if (ioctl(fd, USB_FS_INIT, &init) != 0)
        return -errno;
    struct usb_fs_open o;
    memset(&o, 0, sizeof(o));
    o.max_bufsize = 64;
    o.max_frames = 1;
    o.ep_no = EP_OUT_NO; /* the only OUT endpoint in Xbox mode (wheellook) */
    int rc = ioctl(fd, USB_FS_OPEN, &o) == 0 ? 0 : -errno;
    const int opened_ep = rc == 0;
    if (!rc) {
        memcpy(data, G920_SWITCH, sizeof(G920_SWITCH));
        length[0] = sizeof(G920_SWITCH);
        struct usb_fs_start s;
        memset(&s, 0, sizeof(s));
        rc = ioctl(fd, USB_FS_START, &s) == 0 ? 0 : -errno;
        if (!rc) {
            int e = EBUSY;
            for (int i = 0; i < 1000 && (e == EBUSY || e == EINTR); i++) {
                struct usb_fs_complete c;
                memset(&c, 0, sizeof(c));
                e = ioctl(fd, USB_FS_COMPLETE, &c) == 0 ? 0 : errno;
                usleep(1000);
            }
            /* the wheel may leave before it confirms: whether it comes back in the new mode is what counts */
            probe_log("switch command sent: result %d, USB status %d\n", e, ep.status);
            sleep(4); /* let it leave before the connection is closed */
        }
    }
    if (opened_ep) {
        struct usb_fs_close c;
        memset(&c, 0, sizeof(c));
        (void)ioctl(fd, USB_FS_CLOSE, &c);
    }
    struct usb_fs_uninit u;
    memset(&u, 0, sizeof(u));
    (void)ioctl(fd, USB_FS_UNINIT, &u);
    return rc;
}

int g920usb_switch(void)
{
    uint16_t pid = 0;
    int fd = find(O_RDWR, &pid);
    if (fd < 0)
        return G920USB_NONE;
    const int rc = pid == G920_PID_XBOX ? send_switch(fd) : 0;
    close(fd);
    if (rc)
        return rc;
    for (int i = 0; i < 15; i++) {
        sleep(1);
        fd = find(O_RDONLY, &pid);
        if (fd < 0)
            continue;
        close(fd);
        if (pid == G920_PID_HID) {
            sleep(8); /* it turns from stop to stop to find its middle */
            return 0;
        }
    }
    return -ETIMEDOUT;
}

int g920usb_open(void)
{
    uint16_t pid = 0;
    int rc;
    g_fd = find(O_RDWR, &pid);
    if (g_fd < 0)
        return G920USB_NONE;
    if (pid != G920_PID_HID) {
        close(g_fd);
        g_fd = -1;
        return G920USB_XBOX;
    }
    static uint8_t desc[1024];
    struct usb_ctl_request q;
    memset(&q, 0, sizeof(q));
    q.ucr_data = desc;
    q.ucr_flags = USB_SHORT_XFER_OK;
    q.ucr_request.bmRequestType = UT_READ_INTERFACE;
    q.ucr_request.bRequest = UR_GET_DESCRIPTOR;
    USETW(q.ucr_request.wValue, UDESC_REPORT << 8);
    USETW(q.ucr_request.wLength, 168); /* its size, from the wheel's description */
    if (ioctl(g_fd, USB_DO_REQUEST, &q) != 0) {
        rc = -errno;
        goto done;
    }
    const size_t got = q.ucr_actlen > 0 && q.ucr_actlen < (int)sizeof(desc) ? (size_t)q.ucr_actlen : 0;
    rc = -ENXIO;
    if (!g920_parse_descriptor(desc, got, &g_l))
        goto done;
    probe_log("steering bit %d size %d, %d buttons, HID++ %d/%d bytes\n", g_l.steer.bit, g_l.steer.size, g_l.nbuttons,
              g_l.out_long, g_l.out_very_long);

    int iface = 0;
    if (ioctl(g_fd, USB_IFACE_DRIVER_ACTIVE, &iface) == 0) {
        iface = 0;
        if (ioctl(g_fd, USB_IFACE_DRIVER_DETACH, &iface) != 0) {
            rc = -errno;
            goto done;
        }
        probe_log("console driver detached\n");
    }

    g_endpoints = 1;
    if ((rc = open_endpoints()) != 0)
        goto done;

    rc = prepare();

done:
    if (rc)
        g920usb_close();
    return rc;
}

static struct {
    classic_effect e;
    uint8_t slot; /* in the wheel, 0 = none yet */
    uint8_t dirty, stopped;
    uint64_t checked;
} g_ch[CLASSIC_CHANNELS + 1]; /* the last stands for the range, which is not an effect */
static int g_range = 900, g_range_sent = 900;
static int g_gain, g_waiting = -1, g_next;
static uint8_t g_func;
static uint64_t g_asked;
static g920usb_stats g_stats;

void g920usb_forces(classic_state *s, int gain)
{
    for (int i = 0; i < CLASSIC_CHANNELS; i++) {
        if (s->dirty >> i & 1) {
            g_ch[i].e = s->ch[i];
            g_ch[i].dirty = 1;
        } else if (gain != g_gain && g_ch[i].e.on) {
            g_ch[i].dirty = 1;
        }
    }
    s->dirty = 0;
    g_gain = gain;
}

void g920usb_range(int degrees) { g_range = degrees; }

g920usb_stats g920usb_take_stats(void)
{
    const g920usb_stats s = g_stats;
    memset(&g_stats, 0, sizeof(g_stats));
    return s;
}

static int request(int ch, uint8_t func, const uint8_t *p, size_t n, uint64_t now)
{
    uint8_t b[HIDPP_MAX];
    const size_t len = hidpp_request(&g_l, b, g_feature, func, p, n);
    if (!len)
        return -EMSGSIZE;
    memcpy(g_data[OUT], b, len);
    g_len[OUT][0] = (uint32_t)len;
    const int rc = start(OUT);
    if (rc)
        return rc;
    g_tx_busy = 1;
    g_waiting = ch;
    g_func = func;
    g_asked = now;
    g_stats.sent++;
    return 0;
}

/* One request at a time: a force to start again, a changed one, or one to check. */
static int send_next(uint64_t now)
{
    if (g_waiting >= 0 && now - g_asked > 100) {
        g_stats.lost++;
        g_ch[g_waiting].dirty |= g_func == FF_DOWNLOAD;
        if (g_func == FF_SET_APERTURE)
            g_range_sent = 0;
        g_waiting = -1;
    }
    if (g_waiting >= 0 || g_tx_busy)
        return 0;
    if (g_range != g_range_sent) {
        uint8_t p[2];
        range_bytes(p, g_range);
        g_range_sent = g_range;
        return request(CLASSIC_CHANNELS, FF_SET_APERTURE, p, 2, now);
    }
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < CLASSIC_CHANNELS; k++) {
            const int i = (g_next + k) % CLASSIC_CHANNELS;
            if (pass == 0 && g_ch[i].dirty) {
                g_ch[i].dirty = 0;
                if (!g_ch[i].slot && !g_ch[i].e.on) /* never played: nothing to stop */
                    continue;
                uint8_t p[CLASSIC_PARAMS];
                const size_t n = classic_params(&g_ch[i].e, g_ch[i].slot, g_gain, 0, p);
                g_next = i + 1;
                return request(i, FF_DOWNLOAD, p, n, now);
            }
            if (pass == 1 && g_ch[i].slot && g_ch[i].e.on && (g_ch[i].stopped || now - g_ch[i].checked >= CHECK_MS)) {
                const uint8_t p[2] = {g_ch[i].slot, g_ch[i].stopped ? FF_STATE_PLAY : FF_STATE_GET};
                g_stats.restarted += g_ch[i].stopped;
                g_ch[i].stopped = 0;
                g_ch[i].checked = now;
                g_next = i + 1;
                return request(i, FF_EFFECT_STATE, p, 2, now);
            }
        }
    return 0;
}

int g920usb_poll(wheel_input *in, uint32_t *raw)
{
    uint8_t r[64];
    int n, any = 0;
    while ((n = poll_wheel(r)) > 0) {
        const uint8_t *p = NULL;
        if (r[0] != HIDPP_LONG && r[0] != HIDPP_VERY_LONG) {
            any = 1;
            continue;
        }
        const int a = g_waiting >= 0 ? hidpp_answer(r, (size_t)n, g_feature, g_func, &p) : 0;
        if (!a)
            continue;
        const unsigned took = (unsigned)(probe_ms() - g_asked);
        g_stats.slowest_ms = took > g_stats.slowest_ms ? took : g_stats.slowest_ms;
        if (a > 0) {
            g_stats.answered++;
            if (g_func == FF_DOWNLOAD) {
                if (p[0])
                    g_ch[g_waiting].slot = p[0];
            } else if (g_func == FF_EFFECT_STATE) {
                static int shown[4];
                if (p[1] < 4 && shown[p[1]]++ < 3)
                    probe_log("force %d in slot %d: the wheel says state %d (1 stopped, 2 playing)\n", g_waiting, p[0], p[1]);
                g_ch[g_waiting].stopped = p[1] == 1;
            }
        } else {
            if (a == -8 && g_func == FF_DOWNLOAD) /* busy: try again */
                g_ch[g_waiting].dirty = 1;
            if (a == -8 && g_func == FF_SET_APERTURE)
                g_range_sent = 0;
            if (!g_stats.refused++)
                probe_log("the wheel refused request %02x for force %d: error %d\n", g_func, g_waiting, -a);
        }
        g_waiting = -1;
    }
    *in = g_now;
    *raw = g_raw;
    if (n == 0)
        n = send_next(probe_ms());
    return n < 0 ? n : any;
}

void g920usb_panic(void)
{
    uint8_t r[64], b[HIDPP_MAX];
    if (g_fd < 0 || !g_feature)
        return;
    for (int i = 0; i < 50 && g_tx_busy && poll_wheel(r) >= 0; i++)
        usleep(1000);
    const size_t len = hidpp_request(&g_l, b, g_feature, FF_RESET_ALL, NULL, 0);
    memcpy(g_data[OUT], b, len);
    g_len[OUT][0] = (uint32_t)len;
    g_tx_busy = start(OUT) == 0;
    usleep(50000);
}

void g920usb_close(void)
{
    if (g_fd < 0)
        return;
    if (g_feature)
        (void)ask("reset", g_feature, FF_RESET_ALL, NULL, 0, NULL);
    if (g_feature && g_range_sent != 900) {
        uint8_t p[2];
        range_bytes(p, 900);
        (void)ask("range back to 900", g_feature, FF_SET_APERTURE, p, 2, NULL);
    }
    g_range = g_range_sent = 900;
    for (int i = 0; g_endpoints && i < 2; i++) {
        struct usb_fs_close c;
        memset(&c, 0, sizeof(c));
        c.ep_index = (uint8_t)i;
        (void)ioctl(g_fd, USB_FS_CLOSE, &c);
    }
    if (g_endpoints) {
        struct usb_fs_uninit u;
        memset(&u, 0, sizeof(u));
        (void)ioctl(g_fd, USB_FS_UNINIT, &u);
    }
    close(g_fd);
    g_fd = -1;
    g_endpoints = g_tx_busy = 0;
    g_waiting = -1;
    memset(g_ch, 0, sizeof(g_ch));
}
