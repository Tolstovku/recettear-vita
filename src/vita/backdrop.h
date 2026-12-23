#pragma once
int vita_backdrop_begin(int ramp, int action, int plain);
int vita_backdrop_end(void);
void vita_backdrop_draw(int ramp);
void vita_backdrop_free(void);
#if defined(VITA_PAUSE_EARLY) && VITA_PAUSE_EARLY
int vita_backdrop_prepare(void);
#endif
int vita_fx_begin(int ramp, int disabled, int rise, int wobble, int period);
int vita_fx_end(void);
void vita_clear_target(void);
#if defined(VITA_RISE_FADE_FIX) && VITA_RISE_FADE_FIX
/* vita_fx_begin() returns this when it opened a rise snapshot/fade capture
 * (counter 2..31); main keeps such a capture in the live frame's wide mode. */
#define VITA_FX_CAPTURE_RISE 2
/* Called once per completed game step so a zero-step presented picture does
 * not recapture an unchanged counter-2 snapshot. */
void vita_fx_note_step(void);
/* True when carried/capture work must still drop a wide frame to 4:3.  The
 * rise snapshot keeps the live frame's wide mode instead. */
int vita_fx_drops_wide(int carried, int capture);
#endif
