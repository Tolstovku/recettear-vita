#include "input_vita.h"

#include "../input.h"
#include "../recet_ini.h"

bool input_vita_init(struct vita_input *input, const struct recet_ini *config)
{
    input->start_down = false;
#if defined(VITA_INPUT_FRAME_LATCH) && VITA_INPUT_FRAME_LATCH
    input->frame_prev = 0;
    input->frame_latched = 0;
#endif
    input_clear_states();
    input_bindings_load(config);
    /* The stock PC config leaves every skill unbound. Supply the Vita
     * layout only for that case. Preserve intentional gaps in custom maps. */
    bool configured = false;
    for (int b = 0; b < RECET_INI_CONTROLLERS; ++b)
        for (int k = 0; k < RECET_INI_SKILL_KEYS; ++k)
            if (config->skill[b][k]) configured = true;
    if (!configured)
        for (int k = 0; k < RECET_INI_SKILL_KEYS; ++k)
            g_input_bindings[1][RECET_INI_PAD_KEYS + k] = 49 + k;
    return sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG) >= 0;
}

bool input_vita_apply(struct vita_input *input, const SceCtrlData *pad)
{
    static const unsigned slot_buttons[] = {
        SCE_CTRL_UP, SCE_CTRL_RIGHT, SCE_CTRL_DOWN, SCE_CTRL_LEFT,
        SCE_CTRL_CROSS, SCE_CTRL_CIRCLE, SCE_CTRL_SQUARE, SCE_CTRL_TRIANGLE,
        SCE_CTRL_SELECT, SCE_CTRL_LTRIGGER, SCE_CTRL_RTRIGGER,
    };
    const uint8_t no_buttons[16] = {0};
    uint8_t directions[20];
    input_joystick_decode(-1, ((int)pad->lx - 128) * 1000 / 127,
                          ((int)pad->ly - 128) * 1000 / 127,
                          no_buttons, directions);

    for (unsigned slot = 0; slot < sizeof(slot_buttons) / sizeof(slot_buttons[0]); ++slot)
        if (pad->buttons & slot_buttons[slot]) directions[slot] = 1;
    directions[11] = pad->rx < 64;
    directions[12] = pad->ry < 64;
    directions[13] = pad->rx > 191;
    for (int player = 0; player < INPUT_NUM_PLAYERS; ++player)
        g_input_state[player].buttons = 0;
    for (int block = 0; block < INPUT_BINDINGS_BLOCKS; ++block)
        input_apply_joystick_block(g_input_bindings[block], directions, 0x27,
                                   &g_input_state[block / 2].buttons);

    bool start = (pad->buttons & SCE_CTRL_START) != 0;
    bool edge = start && !input->start_down;
    input->start_down = start;
    return edge;
}

bool input_vita_poll(struct vita_input *input)
{
    SceCtrlData pad;
    int count = sceCtrlPeekBufferPositive(0, &pad, 1);
#if defined(VITA_INPUT_FAIL_RELEASE) && VITA_INPUT_FAIL_RELEASE
    if (count <= 0) {
        pad = (SceCtrlData){ .lx = 128, .ly = 128, .rx = 128, .ry = 128 };
        return input_vita_apply(input, &pad);
    }
#else
    if (!count) return false; /* No sample. Avoid a spurious release and Start edge. */
    if (count < 0) pad = (SceCtrlData){ .lx = 128, .ly = 128, .rx = 128, .ry = 128 };
#endif
    return input_vita_apply(input, &pad);
}

#if defined(VITA_INPUT_FRAME_LATCH) && VITA_INPUT_FRAME_LATCH
static int input_vita_sample_pad(SceCtrlData *pad)
{
    int count = sceCtrlPeekBufferPositive(0, pad, 1);
#if defined(VITA_INPUT_FAIL_RELEASE) && VITA_INPUT_FAIL_RELEASE
    if (count <= 0) {
        *pad = (SceCtrlData){ .lx = 128, .ly = 128, .rx = 128, .ry = 128 };
        return 1;
    }
#else
    if (!count) return 0;
    if (count < 0) *pad = (SceCtrlData){ .lx = 128, .ly = 128, .rx = 128, .ry = 128 };
#endif
    return 1;
}

static bool input_vita_sample_common(struct vita_input *input, int consume_latch)
{
    SceCtrlData pad;
    if (!input_vita_sample_pad(&pad)) return false;
    bool start_edge = input_vita_apply(input, &pad);
    uint16_t cur = g_input_state[0].buttons;
    input->frame_latched = (uint16_t)(input->frame_latched |
                                      (uint16_t)(cur & ~input->frame_prev));
    input->frame_prev = cur;
    g_input_state[0].buttons = (uint16_t)(cur | input->frame_latched);
    if (consume_latch) input->frame_latched = 0;
    return start_edge;
}

bool input_vita_frame_sample(struct vita_input *input)
{
    return input_vita_sample_common(input, 0);
}

bool input_vita_tick_sample(struct vita_input *input)
{
    return input_vita_sample_common(input, 1);
}
#endif
