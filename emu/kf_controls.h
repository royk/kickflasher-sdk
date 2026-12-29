/* The knobs, which are rotary encoders on pairs of pins, and the shift register that
 * reads the buttons and the switches in the knobs. As in docs/pinout.md. */
#ifndef KF_CONTROLS_H
#define KF_CONTROLS_H

#include <stdint.h>

#define KF_KNOBS 4

typedef struct {
    int turned; /* counts since power on. Clockwise > 0 */
    int left;   /* counts still to turn */
    int wait;   /* ms until the next one */
} KfEncoder;

/* D15 D16, D21 D22, D23 D2, D26 D27: {port, pin} of A and B. */
static const int KF_PIN_KNOBS[KF_KNOBS][2][2] = {
    {{2, 0}, {0, 3}}, {{2, 4}, {0, 5}}, {{0, 4}, {2, 10}}, {{3, 11}, {6, 9}}};

/* The level of a pin, or -1 if no knob is on it. A leads B clockwise. */
static inline int kf_encoder_level(const KfEncoder *knobs, int port, int pin)
{
    for (int i = 0; i < KF_KNOBS; i++) {
        int phase = knobs[i].turned & 3;
        if (KF_PIN_KNOBS[i][0][0] == port && KF_PIN_KNOBS[i][0][1] == pin)
            return phase == 0 || phase == 3;
        if (KF_PIN_KNOBS[i][1][0] == port && KF_PIN_KNOBS[i][1][1] == pin)
            return phase == 0 || phase == 1;
    }
    return -1;
}

/* Every millisecond, before the firmware reads the pins. What the mouse moved at
 * once is spread over some 30 ms, or the firmware would take it for a fast turn. */
static inline void kf_encoders_tick(KfEncoder *knobs)
{
    for (int i = 0; i < KF_KNOBS; i++) {
        KfEncoder *k = &knobs[i];
        if (k->wait > 0)
            k->wait--;
        if (k->left == 0 || k->wait > 0)
            continue;
        int step = k->left > 0 ? 1 : -1;
        k->turned += step;
        k->left -= step;
        int left = k->left * step;
        k->wait = left > 0 && left < 16 ? 16 / left : 1;
    }
}

/* A 74HC165. */
typedef struct {
    uint8_t down; /* bits 0-3 are the buttons and 4-7 the knobs */
    uint8_t shift;
    int clock;
} KfSwitches;

#define KF_SWITCHES_PORT 1  /* D0, load */
#define KF_SWITCHES_LOAD 12
#define KF_SWITCHES_CLOCK_PORT 2 /* D1 and D3 */
#define KF_SWITCHES_CLOCK 11
#define KF_SWITCHES_DATA 9

static inline void kf_switches_set(KfSwitches *s, int bit, int pressed)
{
    s->down = (uint8_t)(pressed ? s->down | 1 << bit : s->down & ~(1 << bit));
}

/* After every change of its two input pins. */
static inline void kf_switches_step(KfSwitches *s, int load, int clock)
{
    if (!load)
        s->shift = (uint8_t)~s->down;
    else if (clock && !s->clock)
        s->shift = (uint8_t)(s->shift << 1 | 1);
    s->clock = clock;
}

#endif
