#ifndef OPENRECET_INPUT_VITA_H
#define OPENRECET_INPUT_VITA_H

#include <stdbool.h>
#include <psp2/ctrl.h>

struct vita_input {
    bool start_down;
#if defined(VITA_INPUT_FRAME_LATCH) && VITA_INPUT_FRAME_LATCH
    /* Edge latch across presented frames with zero ticks. */
    uint16_t frame_prev;
    uint16_t frame_latched;
#endif
};

struct recet_ini;
bool input_vita_init(struct vita_input *input, const struct recet_ini *config);

/* Maintain both engine masks and return a new Start edge for ESC dispatch. */
bool input_vita_apply(struct vita_input *input, const SceCtrlData *pad);
bool input_vita_poll(struct vita_input *input);

#if defined(VITA_INPUT_FRAME_LATCH) && VITA_INPUT_FRAME_LATCH
/* Sample once per presented frame (latch rising edges for the
 * next simulation tick) and once per simulation tick (consume the latch). */
bool input_vita_frame_sample(struct vita_input *input);
bool input_vita_tick_sample(struct vita_input *input);
#endif

#endif
