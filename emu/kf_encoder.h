/* The knobs: rotary encoders on pairs of pins, as in docs/pinout.md. */
#ifndef KF_ENCODER_H
#define KF_ENCODER_H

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

#endif
