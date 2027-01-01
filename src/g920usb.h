/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The G920 in HID mode over /dev/ugen: controls and HID++ requests (the parts proven by wheelforce). */
#pragma once

#include "classic.h"
#include "g920.h"

#define G920USB_NONE (-1001) /* no G920 */
#define G920USB_XBOX (-1002) /* still in Xbox mode */

/* Takes the wheel out of Xbox mode, as wheelswitch does; it leaves and comes back, turning by itself. About 15 seconds.
 * 0, or < 0: -ETIMEDOUT if it did not come back. */
int g920usb_switch(void);
/* Takes the wheel over from the console and turns its centring spring off. 0, or < 0. */
int g920usb_open(void);
/* The newest state. 1 = something new, 0 = nothing new, < 0 = the wheel is gone. */
int g920usb_poll(wheel_input *in, uint32_t *raw);
/* The forces to play from now on, in percent of what the game asked. g920usb_poll sends them. They have no
 * time limit: changing an effect does not restart its clock, so a limit would silence it for good (the likely cause of
 * version 2 going quiet). Instead the wheel is asked every CHECK_MS whether each force still plays, and told to play it if not. */
#define CHECK_MS 500
void g920usb_forces(classic_state *s, int gain);
/* The rotation from lock to lock; g920usb_poll sends it if it is new. */
void g920usb_range(int degrees);
typedef struct {
    unsigned sent, answered, refused, lost, restarted, slowest_ms;
} g920usb_stats;
g920usb_stats g920usb_take_stats(void);
/* For a crash handler: stops every force without waiting for an answer. */
void g920usb_panic(void);
/* Stops every force and lets go of the wheel. */
void g920usb_close(void);
