/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The settings page with a made-up drive behind it, to try on a computer: webdemo <folder> <port> */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/web.h"

static volatile sig_atomic_t g_end;
static void end(int s) { (void)s; g_end = 1; }

int main(int argc, char **argv)
{
    static web_shared w;
    if (argc < 3)
        return 2;
    signal(SIGTERM, end), signal(SIGINT, end), signal(SIGPIPE, SIG_IGN);
    const int rc = web_start(&w, argv[1], atoi(argv[2]));
    if (rc) {
        printf("could not start: %d\n", rc);
        return 1;
    }
    static classic_state game, out;
    tuning_filter f = {{0}, 0};
    for (uint64_t t = 0; !g_end; t += 16) {
        const double s = (double)t / 1000, bend = sin(s * 0.9) * (0.6 + 0.4 * sin(s * 0.23));
        const int v = 128 + (int)(bend * 70 + sin(s * 23) * 6);
        const uint8_t p[7] = {0x11, 0x08, (uint8_t)v, 0x80};
        classic_packet(&game, p, 7);
        pthread_mutex_lock(&w.lock);
        const tuning tn = w.t;
        const int stopped = w.stopped;
        pthread_mutex_unlock(&w.lock);
        tuning_apply(&tn, &game, 100, t, &f, &out);
        pthread_mutex_lock(&w.lock);
        w.playing = 1;
        w.steer = (uint16_t)(32768 - bend * 9000);
        w.raw[0] = (uint16_t)(65535 * (0.5 + 0.5 * cos(s * 0.9))), w.raw[1] = (uint16_t)(65535 * (bend > 0.5 ? bend : 0));
        for (int i = 0; i < 3; i++)
            w.out[i] = tuning_pedal(&tn, i, w.raw[i]);
        w.asked[w.forces % WEB_FORCES] = (int16_t)(game.ch[0].level * 1000 / 32767);
        w.sent[w.forces % WEB_FORCES] = (int16_t)(stopped ? 0 : out.ch[0].level * 1000 / 32767);
        w.forces++;
        pthread_mutex_unlock(&w.lock);
        usleep(16000);
    }
    web_stop();
    return 0;
}
