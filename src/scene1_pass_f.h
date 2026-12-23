/*
 * scene1_pass_f.h — FUN_004161c7 Pass F (lines L423-481, 0x4172ab..0x4174f9).
 *
 * The wide-followup walker's last per-record pass: one textured strip
 * (DAT_00648698) per records-A slot whose TYPE == 0x92 and AGE >= 0,
 * world = T(pos) S(param2/200 * scale * 0.005) RotZ RotX RotY, diffuse
 * from a 9-entry colour cycle by slot % 9.  It runs on the walker's state
 * (Z off, effect.bmp bound, FVF 0x142) and sets none itself.
 */

#ifndef OPENRECET_SCENE1_PASS_F_H
#define OPENRECET_SCENE1_PASS_F_H

#if defined(_WIN32) || defined(__vita__)

struct IDirect3DDevice8;

/* Walk g_scene1_records_a[0 .. g_scene1_records_a_count) and draw one
 * strip per type-0x92 record.  No-op when dev is NULL or the count is
 * zero.  Changes only the world matrix. */
void scene1_pass_f_render(struct IDirect3DDevice8 *dev);

#endif /* _WIN32 */

#endif /* OPENRECET_SCENE1_PASS_F_H */
