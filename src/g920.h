/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Logitech G920 logic with no console calls, so it can be tested on a PC.
 *
 * The wheel powers up as 046d:c261 (Xbox mode) and becomes 046d:c262 (a HID wheel) after G920_SWITCH
 * is sent to its interrupt OUT endpoint (Linux xpad.c). As a HID wheel its report layout is read from its
 * own HID descriptor rather than assumed. Force feedback is HID++ feature 0x8123 (Linux hid-logitech-hidpp.c). */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "controls.h"

#define G920_VID 0x046d
#define G920_PID_XBOX 0xc261
#define G920_PID_HID 0xc262

extern const uint8_t G920_SWITCH[5];

/* ---------------------------------------------------------------- input reports */

typedef struct {
    uint8_t id;    /* report ID, 0 = the wheel sends none */
    uint16_t bit;  /* offset in the report, report ID byte included */
    uint8_t size;  /* bits; 0 = the wheel has no such control */
    int32_t lo, hi;
} g920_field;

#define G920_MAX_BUTTONS 32

typedef struct {
    g920_field steer, pedal[3], hat; /* pedal: gas (Y), brake (Z), clutch (Rz) */
    g920_field button[G920_MAX_BUTTONS]; /* [0] = HID button 1 */
    int nbuttons;
    int out_long, out_very_long; /* bytes, ID included, of output reports 0x11 / 0x12; 0 = not declared */
} g920_layout;

/* 1 if the descriptor is a wheel's (it has a steering axis and at least two pedals). */
int g920_parse_descriptor(const uint8_t *d, size_t n, g920_layout *l);

/* 0 (and *in left alone) if r is not the wheel's input report. raw_buttons: bit i = HID button i+1; may be NULL. */
int g920_read(const g920_layout *l, const uint8_t *r, size_t len, wheel_input *in, uint32_t *raw_buttons);

/* ---------------------------------------------------------------- HID++ force feedback */

#define HIDPP_LONG 0x11
#define HIDPP_VERY_LONG 0x12
#define HIDPP_MAX 64
#define HIDPP_FF_PAGE 0x8123

/* function byte: function << 4 | software ID 1 */
#define HIDPP_ROOT_GET_FEATURE 0x01
#define FF_GET_INFO 0x01
#define FF_RESET_ALL 0x11
#define FF_DOWNLOAD 0x21
#define FF_EFFECT_STATE 0x31 /* slot, then: */
#define FF_STATE_GET 0
#define FF_STATE_PLAY 2
#define FF_SET_APERTURE 0x61
#define FF_GET_APERTURE 0x51
#define FF_GET_GAINS 0x71
#define FF_SET_GAINS 0x81

#define FF_SPRING 0x06

/* Builds a request; returns its length on the wire, or 0 if it doesn't fit the wheel's reports. */
size_t hidpp_request(const g920_layout *l, uint8_t out[HIDPP_MAX], uint8_t feature, uint8_t func,
                     const uint8_t *params, size_t n);

/* Is r the answer to that request? 0 no, 1 yes (*params points into r), < 0 the wheel's error code, negated. */
int hidpp_answer(const uint8_t *r, size_t len, uint8_t feature, uint8_t func, const uint8_t **params);

/* Parameters of FF_DOWNLOAD for a spring or damper that starts at once and never ends. slot 0 = a new one.
 * pct 0..100. */
#define FF_CONDITION_LEN 18
void ff_condition(uint8_t p[FF_CONDITION_LEN], uint8_t slot, uint8_t type, int pct);
