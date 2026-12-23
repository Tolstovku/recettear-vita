/*
 * host_math3d.c — scalar mirror of the D3DX8 SSE2 helpers that
 * map_collision.c calls.  Used only by the host differential/benchmark tests:
 * each primitive performs the same float-rounded operation order as
 * math3d.c's SSE intrinsics (-ffp-contract=off is required), so
 * old and new map_collision.c share identical math on any host.
 */
#include "math3d.h"
#include <stdint.h>
#include <string.h>

static float sf_bits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t su_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

typedef struct { float v[4]; } v4;
static v4 v_from_bits(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    v4 r = {{ sf_bits(a), sf_bits(b), sf_bits(c), sf_bits(d) }};
    return r;
}
static v4 v_from_u32(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    v4 r;
    r.v[0] = sf_bits(a); r.v[1] = sf_bits(b); r.v[2] = sf_bits(c); r.v[3] = sf_bits(d);
    return r;
}
/* Reinterpret lanes as uint32. */
static void v_to_u(v4 x, uint32_t o[4])
{
    for (int i = 0; i < 4; i++) o[i] = su_bits(x.v[i]);
}
static v4 v_from_ubits(const uint32_t o[4])
{
    v4 r;
    for (int i = 0; i < 4; i++) r.v[i] = sf_bits(o[i]);
    return r;
}
#define VOP(name, op) \
static v4 name(v4 a, v4 b) { v4 r; for (int i = 0; i < 4; i++) r.v[i] = op; return r; }
VOP(v_add, a.v[i] + b.v[i])
VOP(v_sub, a.v[i] - b.v[i])
VOP(v_mul, a.v[i] * b.v[i])
VOP(v_and, sf_bits(su_bits(a.v[i]) & su_bits(b.v[i])))
VOP(v_or,  sf_bits(su_bits(a.v[i]) | su_bits(b.v[i])))
VOP(v_xor, sf_bits(su_bits(a.v[i]) ^ su_bits(b.v[i])))
VOP(v_andnot, sf_bits((~su_bits(a.v[i])) & su_bits(b.v[i])))
#undef VOP
static v4 v_shuf(v4 a, v4 b, unsigned imm)
{
    v4 r;
    r.v[0] = a.v[(imm >> 0) & 3];
    r.v[1] = a.v[(imm >> 2) & 3];
    r.v[2] = b.v[(imm >> 4) & 3];
    r.v[3] = b.v[(imm >> 6) & 3];
    return r;
}
static v4 v_unpacklo(v4 a, v4 b)
{
    v4 r = {{ a.v[0], b.v[0], a.v[1], b.v[1] }};
    return r;
}
static v4 v_cmpneq(v4 a, v4 b)
{
    v4 r;
    for (int i = 0; i < 4; i++) r.v[i] = sf_bits((a.v[i] != b.v[i]) ? ~0u : 0u);
    return r;
}

static v4 d3dx_sincos(v4 x0)
{
    const v4 ABS = v_from_u32(0x7fffffffu, 0x7fffffffu, 0x7fffffffu, 0x7fffffffu);
    const v4 SGN = v_from_u32(0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u);
    const v4 TWO_OVER_PI = v_from_u32(0x3f22f983u, 0x3f22f983u, 0x3f22f983u, 0x3f22f983u);
    const v4 MAGIC = v_from_u32(0x4b000000u, 0x4b000000u, 0x4b000000u, 0x4b000000u);
    const v4 PIO2 = v_from_u32(0x3fc90000u, 0x39fda000u, 0x33a22000u, 0x2c34611au);
    const v4 MANT = v_from_u32(0x007fffffu, 0x007fffffu, 0x007fffffu, 0x007fffffu);
    const v4 ZERO = v_from_u32(0, 0, 0, 0);
    const v4 C3 = v_from_u32(0xb94ca1f0u, 0x37ccf5ceu, 0xb94ca1f0u, 0x37ccf5ceu);
    const v4 C2 = v_from_u32(0x3c08839du, 0xbab6061au, 0x3c08839du, 0xbab6061au);
    const v4 C1 = v_from_u32(0xbe2aaaa3u, 0x3d2aaaa5u, 0xbe2aaaa3u, 0x3d2aaaa5u);
    const v4 C0 = v_from_u32(0x3f800000u, 0xbf000000u, 0x3f800000u, 0xbf000000u);
    const v4 D0 = v_from_u32(0, 0x3f800000u, 0, 0x3f800000u);

    v4 x1 = x0;
    x0 = v_and(x0, ABS);
    x1 = v_and(x1, SGN);
    v4 x2 = x0;
    x0 = v_mul(x0, TWO_OVER_PI);
    v4 x4 = PIO2;
    x0 = v_add(x0, MAGIC);
    v4 x3 = x0;
    x0 = v_sub(x0, MAGIC);
    x4 = v_mul(x4, x0);
    x2 = v_sub(x2, x4);
    x4 = v_shuf(x4, x4, 0x39);
    x2 = v_sub(x2, x4);
    x4 = v_shuf(x4, x4, 0x39);
    x2 = v_sub(x2, x4);
    x4 = v_shuf(x4, x4, 0x39);
    x2 = v_sub(x2, x4);
    x4 = v_mul(x2, x2);
    x3 = v_and(x3, MANT);
    uint32_t q[4], q0[4], q3[4], q7[4], x1u[4];
    v_to_u(x3, q);
    v_to_u(x1, x1u);
    for (int i = 0; i < 4; i++) {
        q0[i] = q[i] & 1u;
        q3[i] = q[i] - q0[i];
        q7[i] = q[i] + q0[i];
        q3[i] = (q3[i] & 2u) << 30;
        q7[i] = (q7[i] & 2u) << 30;
        q3[i] ^= x1u[i];
        q0[i] <<= 30;
    }
    v4 x0m = v_cmpneq(v_from_ubits(q0), ZERO);
    v4 x5 = v_mul(C3, x4);
    x5 = v_add(x5, C2);
    x5 = v_mul(x5, x4);
    x5 = v_add(x5, C1);
    x5 = v_mul(x5, x4);
    x5 = v_add(x5, C0);
    v4 x2u = v_unpacklo(x2, x4);
    x5 = v_mul(x5, x2u);
    x5 = v_add(x5, D0);
    v4 x2b = x0m;
    v4 x0b = v_and(x0m, x5);
    v4 x2c = v_andnot(x2b, x5);
    x2c = v_shuf(x2c, x2c, 0xb1);
    x0b = v_or(x0b, x2c);
    v4 x7 = v_unpacklo(v_from_ubits(q7), v_from_ubits(q3));
    return v_xor(x0b, x7);
}

void mat4_identity(float out[16])
{
    static const float ident[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    };
    memcpy(out, ident, sizeof ident);
}

void mat4_translation(float out[16], float tx, float ty, float tz)
{
    mat4_identity(out);
    out[12] = tx;
    out[13] = ty;
    out[14] = tz;
}

void mat4_mul(float out[16], const float a[16], const float b[16])
{
    v4 b0, b1, b2, b3, r[4];
    memcpy(b0.v, b + 0, 16);
    memcpy(b1.v, b + 4, 16);
    memcpy(b2.v, b + 8, 16);
    memcpy(b3.v, b + 12, 16);
    for (int i = 0; i < 4; i++) {
        float a0 = a[i * 4 + 0], a1 = a[i * 4 + 1], a2 = a[i * 4 + 2], a3 = a[i * 4 + 3];
        v4 s0, s1, s2, s3, acc;
        for (int j = 0; j < 4; j++) s0.v[j] = a0;
        for (int j = 0; j < 4; j++) s1.v[j] = a1;
        for (int j = 0; j < 4; j++) s2.v[j] = a2;
        for (int j = 0; j < 4; j++) s3.v[j] = a3;
        acc = v_mul(s0, b0);
        acc = v_add(acc, v_mul(s1, b1));
        acc = v_add(acc, v_mul(s2, b2));
        r[i] = v_add(acc, v_mul(s3, b3));
    }
    for (int i = 0; i < 4; i++) memcpy(out + i * 4, r[i].v, 16);
}

void vec3_transform(float out[4], const float v[3], const float m[16])
{
    v4 r0, r1, r2, r3;
    memcpy(r0.v, m + 0, 16);
    memcpy(r1.v, m + 4, 16);
    memcpy(r2.v, m + 8, 16);
    memcpy(r3.v, m + 12, 16);
    v4 vx = v_from_bits(su_bits(v[0]), su_bits(v[0]), su_bits(v[0]), su_bits(v[0]));
    v4 vy = v_from_bits(su_bits(v[1]), su_bits(v[1]), su_bits(v[1]), su_bits(v[1]));
    v4 vz = v_from_bits(su_bits(v[2]), su_bits(v[2]), su_bits(v[2]), su_bits(v[2]));
    v4 xy = v_add(v_mul(vx, r0), v_mul(vy, r1));
    v4 zw = v_add(v_mul(vz, r2), r3);
    v4 o = v_add(xy, zw);
    memcpy(out, o.v, 16);
}

void mat4_rotation_y(float out[16], float radians)
{
    v4 rad = v_from_bits(su_bits(radians), su_bits(radians), su_bits(radians), su_bits(radians));
    v4 x0 = d3dx_sincos(rad);
    x0 = v_shuf(x0, x0, 0x50);
    x0 = v_and(x0, v_from_u32(~0u, 0, ~0u, 0));
    v4 row0 = v_xor(v_from_u32(0, 0, 0x80000000u, 0), x0);
    v4 row1 = v_from_u32(0, 0x3f800000u, 0, 0);
    v4 row2 = v_shuf(x0, x0, 0x46);
    v4 row3 = v_from_u32(0, 0, 0, 0x3f800000u);
    memcpy(out + 0, row0.v, 16);
    memcpy(out + 4, row1.v, 16);
    memcpy(out + 8, row2.v, 16);
    memcpy(out + 12, row3.v, 16);
}
