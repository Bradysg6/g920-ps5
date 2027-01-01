/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The settings page: a small HTTP server for phones and laptops on the home network, on a thread of its own.
 *   GET /              the page
 *   GET /api/state     settings, their ranges and the profiles
 *   GET /api/live?since=N   the wheel now, and the force samples after number N
 *   POST /api/set      "key=value" lines
 *   POST /api/stop, /api/go            forces off / on
 *   POST /api/load, /api/save, /api/delete   a profile name
 * Only requests that name an address (not a host name) are answered, and changes need the header X-Wheel, so a web site
 * open in the same browser cannot use it. Anyone on the same network can. */
#pragma once

#include <pthread.h>
#include <stdint.h>

#include "tuning.h"

#define WEB_PORT 8920
#define WEB_FORCES 256u
#define WEB_NAME 24
#define WEB_PROFILES 24

typedef struct {
    pthread_mutex_t lock; /* held only to copy */
    tuning t;
    char profile[WEB_NAME]; /* the last one loaded or saved */
    unsigned version;       /* goes up with every change */
    int stopped;            /* the page's stop button */
    /* live, from the main loop */
    int playing;            /* the game is asking for the wheel */
    uint16_t steer, raw[3], out[3];
    uint32_t buttons, gear;
    uint32_t forces;        /* samples so far */
    int16_t asked[WEB_FORCES], sent[WEB_FORCES]; /* percent * 10, + = left */
} web_shared;

/* Loads the settings from dir (or the first values) and serves them. 0, or -errno: then only the page is missing. */
int web_start(web_shared *w, const char *dir, int port);
void web_stop(void); /* also saves what is not saved yet */
/* 1 if text is a name a profile can have. */
int web_name_ok(const char *text);
