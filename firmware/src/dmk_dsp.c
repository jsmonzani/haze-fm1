/* SPDX-License-Identifier: GPL-3.0-only */
/* Demake's sound (docs/plan.md, 2.1, 1.2, 1.3): the owner's recordings are the core. The sampler reads them as 4-bit
 * block ADPCM straight from flash, pitched by a Q16 phase with linear interpolation, looped where tools/gen_samples.py
 * found the seam; each voice has a state-variable filter of eight types and an envelope. Each synth has its MOTION
 * (chorus and the like; vibrato and drift on the voices' pitch), its DELAY (a delay, a ping-pong, the tape echo and the
 * grains: an 8-bit mu-law line, its loop filtered and clipped) and its own REVERB (the owner, 2026-10-25: ROOM, PLATE,
 * SPRING and a small HALL, at half rate); one shared SPACE, the huge reverbs (the owner, 2026-10-26: an eight-line
 * network at half rate that every synth sends to); then on the whole mix its COLOUR (saturate, crush, lossy, noise,
 * warm, distort) and its MEDIA (tape, cassette, VHS, vinyl, radio, dictaphone), and a soft limiter. 12 voices shared
 * by the three synths, half of them on the second core when there is one. Integer only. Included by dmk_core.c. */

#define FULL (1 << 24)
#define XG_STEP (32768 / 16)                            /* a type change's fade, a block's step of the share: 16 blocks */

#ifdef DMK_METER                                        /* the host's meters: where a sound runs out of room */
static struct { int32_t pre_max, syn_max, voice_max; uint32_t knee, sat_line, sat_rv, sat_sp, clamp_v; } dmeter;
#define METER(x) (x)
#else
#define METER(x) ((void)0)
#endif
static inline int32_t sat16(int32_t v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }
static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
/* products past 32 bits. On the FM-1 a 32 x 32 -> 64-bit multiply beside a load now and then leaves a register a bit
 * off (felucca-bsp docs/CPU.md; MONO2K's crashes, its 79db193; Demake's 0.4.21 had 81, a player's red screens):
 * tools/fm1/build.py fails a build with one. A coefficient's product, (a v) >> sh with |a| < 2^(31 - sh), in two
 * 32-bit halves, exact (v's high part by a, its low part by a, shifted: no 64-bit multiply); the rest out of line on
 * the FM-1 (DMK_MUL_OUT), each its product used at once; inline elsewhere, the same results */
static inline int32_t mulc(int32_t a, int32_t v, int sh) { return a * (v >> sh) + ((a * (v & ((1 << sh) - 1))) >> sh); }
#ifdef DMK_MUL_OUT
#define MUL_FN static __attribute__((noinline))
#else
#define MUL_FN static inline
#endif
MUL_FN int32_t mul14(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 14); }
MUL_FN int32_t mul16(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 16); }
MUL_FN int32_t mul24(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 24); }
MUL_FN uint32_t mulu16(uint32_t a, uint32_t b) { return (uint32_t)(((uint64_t)a * b) >> 16); }
/* a one-pole's step towards x, (x - s) c / 2^15 (c Q15), or (x - s) / 2^sh: at least one either way, so it reaches x
 * and stays there (a floored step stalls short of it, below zero: a tail held on that offset for ever, made louder by
 * whatever gain comes after) */
static inline int32_t op_step(int32_t s, int32_t x, int32_t c) { int32_t t = (x - s) * c; return s + ((t + ((~t >> 31) & 32767)) >> 15); }
static inline int32_t op_sh(int32_t s, int32_t x, int sh) { int32_t t = x - s; return s + ((t + ((~t >> 31) & ((1 << sh) - 1))) >> sh); }
/* (rounded away from zero: up a step going up, down going down, never past x) */

static inline int32_t sinp(uint32_t ph)                 /* Q15, linear between the table's points */
{
    uint32_t i = ph >> 22, f = (ph >> 6) & 0xFFFFu;
    int32_t a = T_SIN[i], b = T_SIN[i + 1];
    return a + (((b - a) * (int32_t)f) >> 16);          /* |b - a| <= 202: no overflow */
}

/* -131072..131072 in, through a 257-point curve (the limiter's, the tape's) */
static inline int32_t curve(const int16_t *t, int32_t x)
{
    int32_t u, i, f;
    if (x >= 131071) return t[256];
    if (x <= -131071) return t[0];
    u = x + 131072; i = u >> 10; f = u & 1023;
    return t[i] + (((t[i + 1] - t[i]) * f) >> 10);
}

#include "dsp_synth.h"
#include "dsp_synth_fx.h"
#include "dsp_media.h"
#include "dsp_fx.h"
#ifdef DMK_BENCH
/* a known load for the device's calibration (docs/plan.md, 1.1): bench_level times a fixed integer kernel per
 * sample, K1 on the bench build; the host counts its instructions a level, the FM-1's meter shows its share */
static int bench_level;
static volatile int32_t bench_sink;
static void bench_block(int n)
{
    uint32_t x = (uint32_t)bench_sink | 1u;
    int32_t acc = 0;
    int i, k;
    for (i = 0; i < n; i++)
        for (k = 0; k < bench_level; k++) { x = x * 1664525u + 1013904223u; acc += (int32_t)(x >> 16) * 3; }
    bench_sink = acc ^ (int32_t)x;
}
#endif

/* a synth's three rows. A row whose type changes fades its effect out (5.8 ms), takes the new type and fades it in:
 * a type swapped in place clicks. MEDIA's line and the chorus's are written while their row is off, so a type
 * coming in reads the sound as it is, not what was there when it last ran */
static int xg_next(int sy, int row, int want)           /* the row's share at the block's end; its type taken when out */
{
    int32_t g;
    if (want != fx[sy].cur[row] && !fx[sy].cur[row]) { fx[sy].cur[row] = (uint8_t)want; fx[sy].xg[row] = 0; fx_enter(sy, row, want); }   /* from off: in */
    g = fx[sy].xg[row];
    g += want != fx[sy].cur[row] ? -XG_STEP : XG_STEP;
    return g < 0 ? 0 : g > 32768 ? 32768 : g;
}
static void xg_mix(int32_t *y, const int32_t *dry, int32_t g0, int32_t g1)
{
    int i;
    for (i = 0; i < DMK_SUB; i++) y[i] = dry[i] + mulc(g0 + (g1 - g0) * i / DMK_SUB, y[i] - dry[i], 15);
}
static void rows_run(int s, int32_t *x, int32_t *l, int32_t *r)
{
    const synth_t *p = &syn[s];
    int i;
    {                                                   /* MOTION: here (vibrato and drift are the voices'; COLOUR and
                                                           MEDIA the mix's, gm_side) */
        int want = p->motion == FO_VIB || p->motion == FO_DRIFT ? FO_OFF : p->motion;
        int32_t g1 = xg_next(s, 2, want), g0 = fx[s].xg[2];
        if (fx[s].cur[2]) {
            motion_block(s, x, l, r, fx[s].cur[2]);
            if (g0 < 32768 || g1 < 32768) { xg_mix(l, x, g0, g1); xg_mix(r, x, g0, g1); }
        } else
            for (i = 0; i < DMK_SUB; i++) { l[i] = r[i] = x[i]; ch_buf[s][fx[s].cw++ & (CH_LEN - 1)] = (int16_t)sat16(x[i]); }
        fx[s].xg[2] = g1;
        if (want != fx[s].cur[2] && !g1) { fx[s].cur[2] = (uint8_t)want; fx_enter(s, 2, want); }
    }
}

/* a synth's DELAY (the owner's, 2026-10-25: one a synth, the media one for the mix; 2026-10-26: the shared echo's two
 * kinds too): its line at a quarter of the rate (lofi, and the memory: 0.84 s), the input the synth after its rows.
 * DELAY and PING-PONG read at the tempo's division (dmk_seq sets dtime), glided to a new time; DELAY's two sides a hair
 * apart, PING-PONG's right twice as late and fed back from it, so the repeats go left, right. TAPE ECHO the shared
 * echo's of before: a free time (to 0.69 s) bent as it is turned and by a slow wow, its right a sixteenth later, the
 * loop darkened and driven into the tape's curve. GRAINS: the line read by six grains (below). Its wet glided in and
 * out (a type changed: out, then the new one in) */
#define DL_LEN 9216u                                    /* 0.84 s of 8-bit mu-law at 11.025 kHz: a quarter at 72 */
static uint8_t dl_buf[DMK_SYNTHS][DL_LEN] POOL;
static struct { uint32_t w, wph[2]; int32_t nl, nr, lp, hp, tq, g; uint8_t cur; } dls[DMK_SYNTHS];
/* GRAINS, the shared echo's other kind, a synth's own since 0.4.18: its line read by six grains at once, each from a
 * random moment of the last 0.8 s, as long as SIZE, as often as DENSITY, some an octave or a fifth up as TEXTURE
 * rises, each its own place across the stereo, shaped by a window; a cloud of what was played */
#define GR_N 6
#define GR_MAXLEN ((DL_LEN - 256u) / 2u)                /* (an octave up reads twice its length: both inside the line) */
typedef struct { uint32_t pos, inc, len, age, wph, wst; int16_t pl, pr; } grain_t;   /* (pos Q8; the window's place, Q16) */
static struct { grain_t g[GR_N]; uint32_t clock, rng; } grs[DMK_SYNTHS];
DMK_SMALL static void dl_clear(int s)
{
    uint32_t i;
    for (i = 0; i < DL_LEN; i++) dl_buf[s][i] = 0xFF;   /* (mu-law's silence) */
    dls[s].nl = dls[s].nr = dls[s].lp = dls[s].hp = 0;
    dls[s].tq = (int32_t)((dls[s].cur == DT_TAPE ? syn[s].etime : syn[s].dtime) << 8);
    for (i = 0; i < GR_N; i++) grs[s].g[i].len = 0;
    grs[s].clock = 0;
}
static int32_t dl_at(int s, uint32_t q8)               /* the line q8 (Q8) quarter samples back */
{
    int32_t i, j;
    if (q8 > (DL_LEN - 2u) << 8) q8 = (DL_LEN - 2u) << 8;   /* (a ping-pong fading out reads twice a delay's time) */
    i = (int32_t)(dls[s].w) - (int32_t)(q8 >> 8);
    if (i < 0) i += DL_LEN;
    j = i ? i - 1 : (int32_t)DL_LEN - 1;
    return T_MULAW[dl_buf[s][i]] + (((T_MULAW[dl_buf[s][j]] - T_MULAW[dl_buf[s][i]]) * (int32_t)(q8 & 255u)) >> 8);
}
/* a quarter-rate step of a synth's grains: a new one begun as DENSITY says (if one is free), each read on */
static void grains_step(int s, const synth_t *p, int32_t *ol, int32_t *orr)
{
    grain_t *g = grs[s].g;
    const uint8_t *m = dl_buf[s];
    int k;
    int32_t l = 0, r = 0;
    grs[s].clock += (uint32_t)p->gdens;
    if (grs[s].clock >= 65536u) {
        grs[s].clock -= 65536u;
        for (k = 0; k < GR_N && g[k].len; k++) {}
        if (k < GR_N) {
            uint32_t rn = xs32(&grs[s].rng), len = (uint32_t)p->glen, inc, back;
            if (len > GR_MAXLEN) len = GR_MAXLEN;
            if (len < 64u) len = 64u;
            if ((int32_t)((rn >> 8) & 127u) < p->gtex) inc = rn & 1u ? 512u : 384u;   /* an octave, or a fifth, up */
            else inc = 254u + (rn >> 30);               /* or as played, a hair off */
            back = len * inc / 256u + 64u + xs32(&grs[s].rng) % (DL_LEN - 2u * len - 128u);
            g[k].pos = (dls[s].w + (back <= dls[s].w ? 0u : DL_LEN) - back) << 8;
            g[k].inc = inc; g[k].len = len; g[k].age = 0; g[k].wph = 0; g[k].wst = (256u << 16) / len;
            g[k].pl = (int16_t)T_PAN[127 - (rn >> 25)]; g[k].pr = (int16_t)T_PAN[rn >> 25];
        }
    }
    for (k = 0; k < GR_N; k++) {
        uint32_t i, j, f;
        int32_t a, b, x, t;
        if (!g[k].len) continue;
        i = g[k].pos >> 8; f = g[k].pos & 255u; j = i + 1u >= DL_LEN ? 0u : i + 1u;
        a = T_MULAW[m[i]]; b = T_MULAW[m[j]];
        x = a + (((b - a) * (int32_t)f) >> 8);
        t = (int32_t)(g[k].wph >> 16);                  /* the window: a parabola over the grain */
        x = (x * ((t * (255 - t)) >> 6)) >> 8;
        l += (x * g[k].pl) >> 15;
        r += (x * g[k].pr) >> 15;
        g[k].pos += g[k].inc;
        if (g[k].pos >= DL_LEN << 8) g[k].pos -= DL_LEN << 8;
        g[k].wph += g[k].wst;
        if (++g[k].age >= g[k].len) g[k].len = 0;
    }
    *ol = l / 2; *orr = r / 2;                          /* (as the shared one came back: half the tape's) */
}
static void syn_delay(int s, int32_t *pl, int32_t *pr)
{
    const synth_t *p = &syn[s];
    int want = p->dtype < DT_N ? p->dtype : DT_OFF, q, k, t;
    int32_t g0 = dls[s].g, g1, to, el, er;
    if (want != dls[s].cur && !dls[s].cur) { dls[s].cur = (uint8_t)want; dl_clear(s); dls[s].g = g0 = 0; }   /* from off: in */
    to = want == dls[s].cur ? p->dmix : 0;
    g1 = g0 + clampi(to - g0, -1024, 1024);
    el = (dls[s].nl * g0) >> 15; er = (dls[s].nr * g0) >> 15;   /* where the last block left it, at its share then */
    t = dls[s].cur;
    if (t)
        for (q = 0; q < 4; q++) {                       /* four steps at a quarter of the rate */
            const int32_t *a = pl + q * 4, *c = pr + q * 4;
            int32_t in = (a[0] + a[1] + a[2] + a[3] + c[0] + c[1] + c[2] + c[3]) >> 3, l, r, gq, dl, dr, al, ar;
            if (t == DT_GRAINS) {                       /* the line as it is played (no regen), the grains reading it */
                dl_buf[s][dls[s].w] = mulaw_enc(curve(T_SAT, in * 2) / 2);
                if (++dls[s].w >= DL_LEN) dls[s].w = 0;
                grains_step(s, p, &l, &r);
            } else {
                int32_t back, v;
                uint32_t tq;
                if (t == DT_TAPE) {                     /* its free time glided (bent as it turns), a slow wow on it */
                    int32_t wow;
                    dls[s].tq += ((int32_t)(p->etime << 8) - dls[s].tq) >> 8;
                    dls[s].wph[0] += 194783u; dls[s].wph[1] += 50663u;   /* 0.5 and 0.13 Hz: ~9 cents, to 2.7 ms */
                    wow = (sinp(dls[s].wph[0]) * 9 + sinp(dls[s].wph[1]) * 6) >> 6;
                    tq = (uint32_t)(dls[s].tq + wow);
                    l = dl_at(s, tq);
                    r = dl_at(s, tq + (tq >> 4));
                } else {
                    dls[s].tq += ((int32_t)(p->dtime << 8) - dls[s].tq) >> 8;
                    tq = (uint32_t)dls[s].tq;
                    l = dl_at(s, tq);
                    r = t == DT_PING ? dl_at(s, tq * 2u) : dl_at(s, tq + (tq >> 6));
                }
                back = t == DT_PING ? r : (l + r) >> 1;
                dls[s].lp += ((back - dls[s].lp) * p->dtone + 16384) >> 15;   /* the loop: its tone, its lows out, soft */
                dls[s].hp += (dls[s].lp * 256 - dls[s].hp) >> 6;
                v = in + (((dls[s].lp - ((dls[s].hp + 128) >> 8)) * p->dfb + 16384) >> 15);
                dl_buf[s][dls[s].w] = mulaw_enc(t == DT_TAPE ? curve(T_SAT, v * 2) / 2 : curve(T_SAT, v));   /* (the tape
                                                           driven as the shared one was, at the mix's level) */
                if (++dls[s].w >= DL_LEN) dls[s].w = 0;
            }
            dls[s].nl = l; dls[s].nr = r;
            gq = g0 + (((g1 - g0) * (q + 1)) >> 2);     /* its share glided across the block, at each step */
            l = (l * gq) >> 15; r = (r * gq) >> 15;
            {                                           /* the dry under it as it rises: to -3.5 dB (both at full were 5
                                                           to 11 dB over the sound) */
                int32_t dg = 32768 - ((gq * 11) >> 5);
                for (k = 0; k < 4; k++) { pl[q * 4 + k] = (pl[q * 4 + k] * (dg >> 3)) >> 12; pr[q * 4 + k] = (pr[q * 4 + k] * (dg >> 3)) >> 12; }
            }
            dl = l - el; dr = r - er; al = el * 4; ar = er * 4;
            for (k = 0; k < 4; k++) {                   /* up to the full rate: a line from the last step to this */
                al += dl; ar += dr;
                pl[q * 4 + k] += al >> 2; pr[q * 4 + k] += ar >> 2;
            }
            el = l; er = r;
        }
    dls[s].g = g1;
    if (want != dls[s].cur && !g1) { dls[s].cur = (uint8_t)want; if (want) dl_clear(s); }
}

/* the whole mix's COLOUR and MEDIA (the owner's: one each, for the mix; the colour since 0.4.17): each side through
 * both, the state of the left in slot 0 and the right in slot 1, the same settings (gcol, gmed) and the same dice, so
 * the two are one; a fade when a type changes. The colour and the tapes at half the level, so they bend as a synth did
 * (the mix is up to twice one); the later media as it is: their crackle, their hiss and the dictaphone's level are
 * their own, not the sound's. Planned a run at a time (a type and a share a block, the dice a type takes on its way
 * in), so the two sides, one on each core, run the same */
static synth_t gcol, gmed;
#define GM_NB (VB_MAX / DMK_SUB)
static int32_t gm_x[2][VB_MAX];                         /* the run's mix, its two sides (in RAM) */
typedef struct {
    int32_t g, g0[GM_NB], g1[GM_NB];
    uint32_t seed;
    uint8_t cur, pend, ty[GM_NB], in[GM_NB];            /* (pend: a type to take in on the next run's first block) */
} mrow_t;
static mrow_t mrow[2];                                  /* the colour, the media */
static int gm_nb;
static void mrow_plan(mrow_t *m, int want, int nb)
{
    int b, enter = m->pend;
    for (b = 0; b < nb; b++) {
        if (want != m->cur && !m->cur) { m->cur = (uint8_t)want; m->g = 0; enter = 1; }   /* from off: in */
        m->ty[b] = m->cur; m->in[b] = (uint8_t)enter; enter = 0;
        m->g0[b] = m->g;
        m->g = clampi(m->g + (want != m->cur ? -XG_STEP : XG_STEP), 0, 32768);
        m->g1[b] = m->g;
        if (want != m->cur && !m->g) { m->cur = (uint8_t)want; enter = 1; }   /* out: the new type from the next block */
        if (m->in[b]) m->seed = m->seed * 1664525u + 1013904223u;
    }
    m->pend = (uint8_t)enter;
}
static int mrow_busy(const mrow_t *m) { return m->cur || m->ty[0] || m->pend; }
#define LIM_KNEE 24575                                  /* where T_LIM begins to bend */
static int32_t gm_lg[2] = {32768, 32768};               /* each side's gain, the rider's (Q15) */
static uint32_t gm_loud[2];                             /* each side's samples ridden down */
static void gm_side(int c)
{
    int b, i;
    int32_t dry[DMK_SUB];
    const mrow_t *mc = &mrow[0], *mm = &mrow[1];
    for (b = 0; b < gm_nb; b++) {
        int32_t *x = &gm_x[c][b * DMK_SUB], g0 = mc->g0[b], g1 = mc->g1[b];
        int t = mc->ty[b], half;
        if (mc->in[b]) { fx_enter(c, 0, t); fx[c].rng = (mc->seed ^ (c && t == FC_NOISE ? 0x5BD1E995u : 0u)) | 1u; }   /* (the
                                                           same dice both sides: one clock, the same holes; NOISE's hiss
                                                           each its own) */
        if (t) {
            int fading = g0 < 32768 || g1 < 32768;
            for (i = 0; i < DMK_SUB; i++) x[i] = clampi(x[i] / 2, -32767, 32767);   /* (past twice full: held, as the
                                                           colours' one-poles and curves take a synth's range) */
            if (fading) for (i = 0; i < DMK_SUB; i++) dry[i] = x[i];
            colour_block(c, &gcol, x, t);
            if (fading) xg_mix(x, dry, g0, g1);
            for (i = 0; i < DMK_SUB; i++) x[i] *= 2;
        }
        t = mm->ty[b]; half = t && t < FM_VINYL; g0 = mm->g0[b]; g1 = mm->g1[b];
        if (mm->in[b]) { fx_enter(c, 1, t); fx[c].mrng = mm->seed; }
        if (half) for (i = 0; i < DMK_SUB; i++) x[i] /= 2;
        if (t) {
            int fading = g0 < 32768 || g1 < 32768;
            if (fading) for (i = 0; i < DMK_SUB; i++) dry[i] = x[i];
            if (t >= FM_VINYL) media_new(c, &gmed, x, t); else media_block(c, &gmed, x, t);
            if (fading) xg_mix(x, dry, g0, g1);
        } else
            for (i = 0; i < DMK_SUB; i++) tp_buf[c][fx[c].tw++ & (TP_LEN - 1)] = (int16_t)sat16(x[i] / 2);   /* (kept fresh) */
        if (half) for (i = 0; i < DMK_SUB; i++) x[i] *= 2;
        {   /* the rider: the side turned down to the limiter's knee by its block's peak at once, back up over ~100 ms,
             * glided across the block (a player heard distortion: a loud mix was the curve's, flat-topped, 3.6% of it at
             * +10 dBFS); the time it rides counted as GLO's Loud */
            int32_t pk = 0, want, g0 = gm_lg[c], g;
            for (i = 0; i < DMK_SUB; i++) { int32_t a = x[i] < 0 ? -x[i] : x[i]; if (a > pk) pk = a; }
            want = pk > LIM_KNEE ? (LIM_KNEE << 15) / pk : 32768;
            g = want < g0 ? want : g0 + ((want - g0 + 255) >> 8);
            if (g < 32768 || g0 < 32768)
                for (i = 0; i < DMK_SUB; i++) x[i] = mulc(g0 + (((g - g0) * i) >> 4), x[i], 15);
            if (g < 29205) gm_loud[c] += DMK_SUB;           /* (past a decibel down) */
            gm_lg[c] = g;
        }
    }
}
/* a side out through the limiter, with the colour and media's own core, when the mix's width is as it is (else the
 * first core does both, the width first) */
static int16_t *gm_lr;                                  /* the run's out, its two sides interleaved (0: not here) */
static void gm_out(int c)
{
    int i;
    for (i = 0; i < gm_nb * DMK_SUB; i++) {
        gm_lr[i * 2 + c] = (int16_t)curve(T_LIM, gm_x[c][i]);
    }
}
static void gm_job(void) { gm_side(1); if (gm_lr) gm_out(1); }

/* the screen reads these: what each synth sounds, now */
static int32_t syn_peak[DMK_SYNTHS];
static int32_t syn_dc[DMK_SYNTHS];                      /* each synth's DC blocker (a sample's loop can sit off zero) */

/* the lines and the state, silent */
DMK_SMALL static void dsp_reset(void)
{
    uint32_t i;
    gm_lg[0] = gm_lg[1] = 32768;                        /* (the rider at rest: a loud song's riding left a new one quiet) */
    for (i = 0; i < 2 * TP_LEN; i++) tp_buf[i / TP_LEN][i % TP_LEN] = 0;
    for (i = 0; i < DMK_SYNTHS; i++) {                  /* the delays: off (as set, they come in from silence), their
                                                           lines, their grains' dice (renders repeat) */
        dls[i].cur = DT_OFF; dls[i].g = 0;
        dl_clear((int)i);
        dls[i].wph[0] = dls[i].wph[1] = 0;
        grs[i].rng = 0x2545F491u * (i + 1u);
    }
    for (i = 0; i < 2; i++) {                           /* the mix's colour and media: none running */
        uint8_t *z = (uint8_t *)&mrow[i];
        uint32_t k;
        for (k = 0; k < sizeof mrow[i]; k++) z[k] = 0;
        mrow[i].seed = 0x6C8E9CF5u;                     /* (the same dice every start: renders repeat) */
    }
    for (i = 0; i < DMK_SYNTHS * CH_LEN; i++) ch_buf[i / CH_LEN][i % CH_LEN] = 0;
    for (i = 0; i < DMK_SYNTHS; i++) {
        uint8_t *z = (uint8_t *)&fx[i];
        uint32_t k;
        for (k = 0; k < sizeof fx[i]; k++) z[k] = 0;
        fx[i].rng = 0x9E3779B9u * (i + 1u);
        fx[i].mrng = 0x6C8E9CF5u;                       /* (the same for the mix's two sides: one tape, its wow both sides) */
        fx[i].lg[0] = fx[i].lg[1] = fx[i].lg[2] = 32768;
        syn_peak[i] = 0; syn_dc[i] = 0;
        rvs[i].cur = syn[i].rtype < RV_N ? syn[i].rtype : RV_OFF; rvs[i].g = 32768; rvs[i].gin = 0;
        rv_clear((int)i);
    }
    for (i = 0; i < DMK_SYNTHS; i++) {
        vc_tail[i] = 0; syn_last[i] = 0;
        lfo[i].ph = lfo[i].poff = 0; lfo[i].sm = lfo[i].gs = lfo[i].hold = lfo[i].fade = lfo[i].cut = lfo[i].pit = 0; lfo[i].rst = 0;
        lfo[i].rng = 0x2545F491u * (i + 3u); lfo[i].lv = 32768; lfo[i].pl = lfo[i].pr = -1;
    }
    sps.cur = SP_OFF; sps.g = 0;                        /* the Space off: as set, it comes in from silence */
    sp_clear(); sp_rest(); sp_live = 0;
    rv_prev[0] = rv_prev[1] = 0;
}

/* ---- the render: the voices first, a whole call at once, half of them on the second core when there is one; then
 * sample by sample the synths' effects, level, pan, sends, the buses and the limiter */
static int16_t vib_c[DMK_SYNTHS][VB_MAX / DMK_SUB];     /* each synth's vibrato a block, cents Q4: both cores read it */
static int v_frames;

/* the formants for VOWEL, as cutoff indexes (T_SVF): u, o, a, e, i; the cutoff glides through them */
static const uint8_t VOW[5][2] = {{112, 164}, {132, 160}, {156, 175}, {140, 201}, {107, 211}};

/* a step's rate moved by c cents Q4: within half a semitone by the cents table alone, past it (the LFO, the glide)
 * by the semitones' too; at most INC_MAX */
static uint32_t inc_by(uint32_t inc0, int32_t c)
{
    int32_t ct = c / 16, st, r;
    uint32_t inc;
    if (ct >= -50 && ct <= 50) inc = mulu16(inc0, T_CENT[50 + ct]);
    else {
        st = clampi((ct + 4850) / 100 - 48, -48, 48);   /* the nearest semitone (ct >= -4850 after the clamp) */
        r = clampi(ct - st * 100, -50, 50);
        inc = mulu16(mulu16(inc0, T_SEMI[st + 48]), T_CENT[50 + r]);   /* (the first under 2^23) */
    }
    return inc > INC_MAX ? INC_MAX : inc;
}

/* a voice's filter, one sample: its type's response to x */
static inline __attribute__((always_inline)) int32_t vfilt(voice_t *o, int ftype, int32_t x, int32_t f, int32_t f2, int32_t q, int32_t q1)
{
    int32_t y, hp;
    switch (ftype) {
    case FT_LP24: y = svf_step(&o->lp2, &o->bp2, svf_step(&o->lp, &o->bp, x, f, q1, &hp), f, q, &hp); break;
    case FT_LP12: y = svf_step(&o->lp, &o->bp, x, f, q, &hp); break;
    case FT_HP: svf_step(&o->lp, &o->bp, x, f, q, &hp); y = hp; break;
    case FT_BP: svf_step(&o->lp, &o->bp, x, f, q, &hp); y = o->bp; break;
    case FT_NOTCH: y = svf_step(&o->lp, &o->bp, x, f, q, &hp); y += hp; break;
    case FT_PEAK: svf_step(&o->lp, &o->bp, x, f, q, &hp); y = x + o->bp; break;
    case FT_VOWEL: {
        int32_t h2;
        int32_t qv = 1500 + q / 4;                      /* the resonance narrows the formants */
        svf_step(&o->lp, &o->bp, x, f, qv, &hp);
        svf_step(&o->lp2, &o->bp2, x, f2, qv, &h2);
        y = (o->bp + (o->bp2 * 3) / 4) * 3 / 2;
        break;
    }
    default: y = x; break;
    }
    return y;
}

static void voices_run(int half)
{
    int v, i, j, s, b, nb = v_frames / DMK_SUB;
    for (s = 0; s < DMK_SYNTHS; s++) for (i = 0; i < v_frames; i++) vbuf[half][s][i] = 0;
    for (v = half; v < DMK_VOICES; v += 2) {            /* (every other voice: a chord taken in order, low to high, was
                                                           all its high notes, the costly ones, on one core) */
        voice_t *o = &vc[v];
        const synth_t *p = &syn[o->sy];
        /* GRIT: the voice runs every gs-th sample, held for the ones between (the console's rate); its filter's
         * coefficients an octave up for each halving */
        int gs = 1 << p->grit, gi = p->grit * 34;
        for (b = 0; b < nb && o->stage; b++) {
            int32_t e0 = o->env, e1, de, f, q, q1, open, idx, f2 = 0, c = 0, *out = &vbuf[half][o->sy][b * DMK_SUB];
            uint32_t inc, linc = 0;
            if (o->stage == 1) { e1 = e0 + (int32_t)p->atk; if (e1 >= FULL) { e1 = FULL; o->stage = 2; } }
            else if (o->stage == 2) e1 = p->sus + mul16(e0 - p->sus, p->dec);
            else { e1 = mul16(e0, p->rel); if (e1 < 256) { e1 = 0; o->stage = 0; } }
            de = (e1 - e0) / DMK_SUB;
            /* the pitch: MOTION's vibrato (faded in) or drift (a wandering goal, and the note's own detune) */
            if (p->motion == FO_VIB) {
                int fade = 1 + p->ok[3] * 4;
                c = vib_c[o->sy][b] * (o->blocks < fade ? o->blocks : fade) / fade;
            } else if (p->motion == FO_DRIFT) {
                int fast = p->ok[2] > 64;                /* a new goal every 0.37 s (or 0.09 s), glided to */
                if (!(o->blocks & (fast ? 255 : 1023))) { o->rng = o->rng * 1664525u + 1013904223u; o->dgoal = (int16_t)((int32_t)(o->rng >> 23) - 256); }
                o->drift += (int16_t)((o->dgoal - o->drift) / (fast ? 64 : 256));
                c = o->drift * p->ok[0] / 127 + o->det;
            }
            if (o->gl) {                                /* the glide: the way still to go, shrinking */
                c += o->gl;
                {                                       /* toward zero (a negative one floored would stall) */
                    int32_t a = o->gl < 0 ? -o->gl : o->gl;
                    a = mul16(a, p->glide);
                    o->gl = a < 16 ? 0 : o->gl < 0 ? -a : a;
                }
            }
            c += lfo_pit[o->sy][b];                     /* the LFO's pitch, when it is its target */
            if (o->blocks < 65535u) o->blocks++;
            o->m.inc = c ? inc_by(o->m.inc0, c) : o->m.inc0;
            o->sq_inc = (o->lmode == LSRC_SQUARE) ? (c ? inc_by(o->sq_inc0, c) : o->sq_inc0) : 0;
            if (o->l.on) o->l.inc = c ? inc_by(o->l.inc0, c) : o->l.inc0;
            inc = o->m.inc << p->grit;
            if (o->l.on) linc = o->l.inc << p->grit;
            inc = o->m.inc << p->grit;
            if (o->l.on) linc = o->l.inc << p->grit;
            idx = p->cut + mul24(p->fenv, e0) + o->kcut;
            idx += lfo_cut[o->sy][b];                   /* and its cutoff */
            idx = clampi(idx, 0, 255);
            f = T_SVF[gi ? clampi(idx + gi, 0, 255) : idx]; q = p->resq;
            q1 = q < 11469 ? 11469 : q;                 /* LP24: one stage resonates; two would square the peak */
            open = (p->ftype == FT_LP24 || p->ftype == FT_LP12) && idx >= 240 ? idx - 239 : 0;   /* 1..16: to the sample */
            if (p->ftype == FT_VOWEL) {                 /* the cutoff picks the vowel: two band-passes at its formants */
                int pos = idx * 4, a = pos >> 8, t = pos & 255, z = a < 4 ? a + 1 : 4;
                f = T_SVF[clampi(((VOW[a][0] * (256 - t) + VOW[z][0] * t) >> 8) + gi, 0, 255)];
                f2 = T_SVF[clampi(((VOW[a][1] * (256 - t) + VOW[z][1] * t) >> 8) + gi, 0, 255)];
            }
            if (gs == 1 && !o->lay && p->drive <= 256 && o->vg >= 32768) {   /* the plain voice: as it was, no cost */
                for (i = 0; i < DMK_SUB; i++) {
                    int32_t x, y;
                    o->m.ph += inc;
                    while (o->m.ph >= 65536u) {
                        o->m.ph -= 65536u; o->m.a = o->m.b; o->m.b = smp_next_m(o);   /* a one-shot's end ends it */
                    }
                    x = o->m.a + (((o->m.b - o->m.a) * (int32_t)(o->m.ph >> 1)) >> 15);
                    y = vfilt(o, p->ftype, x, f, f2, q, q1);
                    if (open) y += ((x - y) * open) >> 4;   /* the top: the sample as it is, reached gradually (a switch clicks) */
                    METER(dmeter.clamp_v += y > 65536 || y < -65536);
                    METER(dmeter.voice_max = (y < 0 ? -y : y) > dmeter.voice_max ? (y < 0 ? -y : y) : dmeter.voice_max);
                    if (y > 49152 || y < -49152) y = curve(T_LIM, y / 2) * 2;   /* a resonance past full: bent, not cut */
                    o->lastv = (y * ((e0 + de * i) >> 9)) >> 15;   /* (|y| under 65535, the envelope 2^15 at most:
                                                           32 bits) */
                    out[i] += o->lastv;
                    if (!o->stage) { o->lastv = 0; break; }
                }
            } else for (i = 0; i < DMK_SUB; i += gs) {  /* with its layer, drive, velocity or grit */
                int32_t x, y;
                o->m.ph += inc;
                while (o->m.ph >= 65536u) {
                    o->m.ph -= 65536u; o->m.a = o->m.b; o->m.b = smp_next_m(o);
                }
                x = o->m.a + (((o->m.b - o->m.a) * (int32_t)(o->m.ph >> 1)) >> 15);
                if (o->lay) {                           /* the LAYER: sample, noise, square, its tone, blended in */
                    int32_t xl = 0;
                    if (o->lmode == LSRC_NOISE) {
                        int32_t raw = (int32_t)xs32(&o->rng) >> 16;
                        uint32_t c_raw = 1870u * (uint32_t)gs;
                        int32_t c_hp = c_raw < 32767u ? (int32_t)c_raw : 32767;
                        xl = raw - rv_lp(&o->lhp, &o->lhpe, raw, c_hp);
                    } else if (o->lmode == LSRC_SQUARE) {
                        xl = polyblep_square_next(&o->sq_ph, square_inc_mod(o->sq_inc << p->grit, &o->sq_lfo_ph));
                        //xl = polyblep_square_next(&o->sq_ph, o->sq_inc << p->grit);
                    } else if (o->l.on) {
                        o->l.ph += linc;
                        while (o->l.ph >= 65536u) { o->l.ph -= 65536u; o->l.a = o->l.b; o->l.b = smp_next(&o->l); }
                        xl = o->l.a + (((o->l.b - o->l.a) * (int32_t)(o->l.ph >> 1)) >> 15);
                    }
                    o->ltp += ((xl - o->ltp) * p->ltone) >> 15;
                    x += ((o->ltp - x) * p->lblend) >> 15;
                    if (!o->m.on && o->lmode == LSRC_SAMPLE && !o->l.on && o->ltp > -64 && o->ltp < 64) {
                        o->stage = 0; o->env = 0;
                    }
                }
                if (p->drive > 256) x = (curve(T_SAT, (x * p->drive) >> 8) * p->dcomp) >> 8;   /* DRIVE: into the filter */
                y = vfilt(o, p->ftype, x, f, f2, q, q1);
                if (p->drive > 256) { o->bp = curve(T_LIM, o->bp); o->bp2 = curve(T_LIM, o->bp2); }   /* the resonance sings, held */
                if (open) y += ((x - y) * open) >> 4;
                if (y > 49152 || y < -49152) y = curve(T_LIM, y / 2) * 2;
                for (j = 0; j < gs; j++) {              /* (held, under GRIT) */
                    o->lastv = (y * ((e0 + de * (i + j)) >> 9)) >> 15;
                    if (o->vg < 32768) o->lastv = (o->lastv * (o->vg >> 1)) >> 14;
                    out[i + j] += o->lastv;
                }
                if (!o->stage) { o->lastv = 0; break; }
            }
            if (o->stage) o->env = e1;
        }
    }
}
static void voices_job(void) { voices_run(1); }

/* a synth's LFO over the run's blocks: its shape from the phase (a random one held a cycle), smoothed over ~1.5 ms
 * (a square's edge or a new random value would click), times its depth, faded in from the phrase's first note */
static void lfo_run(int s, int nb)
{
    const synth_t *p = &syn[s];
    int b;
    if (!p->ldepth && !lfo[s].gs && !lfo[s].cut && !lfo[s].pit) {   /* off, and all of it glided away: nothing */
        for (b = 0; b < nb; b++) { lfo_c[s][b] = lfo_g[s][b] = lfo_cut[s][b] = 0; lfo_pit[s][b] = 0; }
        lfo[s].sm = 0;
        return;
    }
    for (b = 0; b < nb; b++) {
        int32_t g = 0, c, tc, tp;
        if (p->ldepth) {
            uint32_t was = lfo[s].ph, t;
            int32_t v;
            lfo[s].ph += p->lsync ? lfo[s].sstep : p->lrate;
            if (lfo[s].ph < was) lfo[s].hold = (int32_t)(xs32(&lfo[s].rng) >> 16) - 32768;   /* a new cycle */
            t = lfo[s].ph >> 16;
            switch (p->lshape) {
            case 0: v = sinp(lfo[s].ph); break;
            case 1: v = t < 32768u ? (int32_t)t * 2 - 32767 : 98303 - (int32_t)t * 2; break;   /* triangle */
            case 2: v = 32767 - (int32_t)t; break;      /* ramp, falling */
            case 3: v = t < 32768u ? 32767 : -32767; break;   /* square */
            default: v = lfo[s].hold; break;            /* random, held a cycle */
            }
            lfo[s].sm += (v - lfo[s].sm) >> 2;
            if (lfo[s].fade < 65535) lfo[s].fade++;
            g = p->ldepth;
            if (p->lfade && lfo[s].fade < p->lfade) g = g * lfo[s].fade / p->lfade;
        } else lfo[s].sm = 0;
        lfo[s].gs += (g - lfo[s].gs) >> 4;              /* the depth glided (~6 ms): a fade begun again, DEPTH turned */
        g = lfo[s].gs;
        c = clampi((lfo[s].sm * g) >> 15, -32767, 32767);
        lfo_c[s][b] = (int16_t)c;
        lfo_g[s][b] = (int16_t)g;
        /* the cutoff: to 3.8 octaves either way (the owner: it should be felt); the pitch: an octave, finer low (its
         * depth squared); each slewed toward it, so leaving the target glides back */
        tc = p->ltarget == LT_CUTOFF ? (c * 128) >> 15 : 0;
        tp = p->ltarget == LT_PITCH ? (((c * (g >> 1)) >> 14) * 19200) >> 15 : 0;
        lfo[s].cut += clampi(tc - lfo[s].cut, -8, 8);
        lfo[s].pit += clampi(tp - lfo[s].pit, -1200, 1200);
        lfo_cut[s][b] = (int16_t)lfo[s].cut;
        lfo_pit[s][b] = lfo[s].pit;
    }
}

/* a synth's chain over the run, in place: its voices' halves summed with a stolen voice's tail, its DC out, the
 * limiter's bend, then its rows; vbuf[0] holds its left after, vbuf[1] its right. Each synth's state is its own, so
 * the chains can run on either core */
static int ch_nb;                                       /* blocks this run */
static void chain_run(int s)
{
    int b, i;
    for (b = 0; b < ch_nb; b++) {
        int32_t *pl = &vbuf[0][s][b * DMK_SUB], *pr = &vbuf[1][s][b * DMK_SUB], x[DMK_SUB];
        for (i = 0; i < DMK_SUB; i++) {                 /* half the level through the effects, room for a chord; no DC */
            int32_t v = (pl[i] + pr[i] + vc_tail[s]) >> 2;
            vc_tail[s] -= (vc_tail[s] >> 6) + (vc_tail[s] > 0) - (vc_tail[s] < 0);   /* to zero, ~1.5 ms */
            syn_dc[s] += (v * 4096 - syn_dc[s]) / 512;  /* ~14 Hz, Q12: its stall under a 512th is under */
            x[i] = curve(T_LIM, v - ((syn_dc[s] + 2048) >> 12));   /* a chord past full: bent, never cut */
        }
#ifdef DMK_METER
        for (i = 0; i < DMK_SUB; i++) { int32_t a = x[i] < 0 ? -x[i] : x[i]; if (a > dmeter.syn_max) dmeter.syn_max = a; }
#endif
        rows_run(s, x, pl, pr);
        syn_delay(s, pl, pr);                           /* its DELAY, into its sides and its sends */
        if (syn[s].width != 256)                        /* WIDTH: its sides, narrowed or widened */
            for (i = 0; i < DMK_SUB; i++) {
                int32_t m = (pl[i] + pr[i]) / 2, d = ((pl[i] - pr[i]) * syn[s].width) >> 9;
                pl[i] = m + d; pr[i] = m - d;
            }
    }
}
/* the second core's share of the mix, in two parts: the last synth's chain and its reverb, then a third of the
 * Space's blocks queued a run ago, while this core runs the other two's chains; then the rest of the Space and the
 * first synth's reverb while this core mixes and runs the second's (sp_job). The reverbs' sum in rv_out, which the
 * first part starts */
static void chain_job(void)
{
    int i;
    chain_run(DMK_SYNTHS - 1);
    for (i = 0; i < rv_nb * RV_ST; i++) rv_out[0][i] = rv_out[1][i] = 0;
    if (rv_busy(DMK_SYNTHS - 1)) rv_run(DMK_SYNTHS - 1, rv_out[0], rv_out[1]);
    if (sp_live) sp_work((spq_i1 - spq_i0 + 2u) / 3u);
}

static void metro_take_triggers(int *click, int *accent);

#ifndef METRO_LP_SHIFT
#define METRO_LP_SHIFT 2
#endif

typedef struct {
    uint32_t rng;
    uint32_t total;
    uint32_t rem;
    int32_t amp_q15;
    int32_t lp_q15;
    uint8_t active;
} metro_t;

static metro_t metro = { 0x13579BDFu, 0u, 0u, 0, 0, 0 };

static void metro_trigger(int accent)
{
    metro.total = accent ? (DMK_SR / 40u) : (DMK_SR / 55u);
    if (metro.total < 16u) metro.total = 16u;
    metro.rem = metro.total;
    metro.amp_q15 = accent ? 16384 : 11000;
    metro.lp_q15 = 0;
    metro.active = 1;
}

static inline int32_t metro_sample_q15(void)
{
    uint32_t x;
    int32_t noise_q15, env_q15, raw_q15;

    if (!metro.active || metro.rem == 0u) {
        metro.active = 0;
        metro.lp_q15 = 0;
        return 0;
    }

    x = metro.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    metro.rng = x;

    noise_q15 = (int32_t)x >> 16; /* -32768 .. 32767 */

    {
        const uint32_t done = metro.total - metro.rem;
        const uint32_t att = metro.total >> 3;
        if (att > 0u && done < att) {
            uint32_t num = (done + 1u) * 32768u;
            env_q15 = (int32_t)(num / att);
            if (env_q15 > 32768) env_q15 = 32768;
        } else {
            const uint32_t dec_len = metro.total - (att < metro.total ? att : 0u);
            env_q15 = dec_len > 0u ? (int32_t)((metro.rem * 32768u) / dec_len) : 0;
        }
    }

    metro.rem--;
    if (metro.rem == 0u)
        metro.active = 0;

    /* Produit Q15 * Q15 * Q15 -> >> 30 via deux mul16 (équivalent à >> 32 * 4, sans mul15) */
    {
        int32_t ne = (noise_q15 * env_q15) >> 15;
        raw_q15 = mul16(ne, metro.amp_q15 << 1);
    }

    metro.lp_q15 += (raw_q15 - metro.lp_q15) >> METRO_LP_SHIFT;
    if (!metro.active) {
        int32_t out = metro.lp_q15;
        metro.lp_q15 = 0;
        return out;
    }

    return metro.lp_q15;
}
static void dsp_render(int16_t *lr, int frames)
{
    int b, i, s, n, at;
    for (at = 0; at < frames; at += n) {
        int nb, par, rv_on = 0, sp_on, r0;
        int32_t mg[VB_MAX / DMK_SUB];
        n = frames - at > VB_MAX ? VB_MAX : frames - at;
        v_frames = n;
        nb = n / DMK_SUB;
        for (s = 0; s < DMK_SYNTHS; s++) lfo_run(s, nb);   /* the LFOs: both cores read them */
        for (s = 0; s < DMK_SYNTHS; s++)                /* the vibrato's LFO, a block at a time, before the split */
            for (b = 0; b < nb; b++) {
                fx[s].vib += 3100000u + (uint32_t)syn[s].ok[2] * 74000u;   /* 2..8 Hz, a block at a time */
                vib_c[s][b] = (int16_t)(syn[s].motion == FO_VIB ? sinp(fx[s].vib) * syn[s].ok[0] * 5 / 32768 : 0);   /* to ~40 cents */
            }
        par = dmk_par_begin && dmk_par_begin(voices_job);
        voices_run(0);
        if (par) dmk_par_end(); else voices_run(1);
        /* the song's fades, a step a block; and each synth's way into its reverb a block (its level, the fade, the LFO's
         * tremolo, its AMOUNT): both before the jobs that run the reverbs */
        for (b = 0; b < nb; b++) {
            if (mix_dg) {
                mix_g += mix_dg;
                if (mix_g <= 0) { mix_g = 0; mix_dg = mix_next; mix_next = 0; }
                if (mix_g >= 32768) { mix_g = 32768; mix_dg = mix_next; mix_next = 0; }
            }
            mg[b] = mix_g;
        }
        for (s = 0; s < DMK_SYNTHS; s++) {
            const synth_t *p = &syn[s];
            rv_on |= rv_busy(s);
            for (b = 0; b < nb; b++) {
                int32_t lvl = mg[b] < 32768 ? (p->level * mg[b]) >> 15 : p->level, lv = 32768;
                if (p->ltarget == LT_LEVEL) lv = 32768 - ((lfo_g[s][b] - lfo_c[s][b]) >> 1);
                lv = (lvl * lv) >> 15;
                rv_gb[s][b] = (lv * p->ramt) >> 15;
                sp_gb[s][b] = (lv * p->ssend) >> 15;     /* (and to the Space) */
            }
        }
        rv_nb = nb;
        sp_on = sp_busy();                              /* the Space's queues: from rest as it comes on */
        if (sp_on) sp_tail_left = 1; else if (sp_tail_left) { sp_tail_left--; sp_on = 1; }   /* (and read out as it ends) */
        if (sp_on && !sp_live) sp_rest();
        sp_live = (uint8_t)sp_on;
        /* the chains (and the last synth's reverb, a third of the Space) there, the rest here */
        ch_nb = nb;
        par = dmk_par_begin && dmk_par_begin(chain_job);
        for (s = 0; s < DMK_SYNTHS - 1; s++) chain_run(s);
        if (par) dmk_par_end(); else chain_job();
        /* the SPACE's rest and the first synth's reverb there (the owner: the second core's job); the mix and the second
         * synth's reverb here */
        sp_nb = nb; r0 = rv_busy(0);
        par = (sp_on || r0) && dmk_par_begin && dmk_par_begin(sp_job);
        for (b = 0; b < nb; b++) {
            int32_t L[DMK_SUB], R[DMK_SUB];
            for (i = 0; i < DMK_SUB; i++) L[i] = R[i] = 0;
            for (s = 0; s < DMK_SYNTHS; s++) {
                const synth_t *p = &syn[s];
                const int32_t *sl = &vbuf[0][s][b * DMK_SUB], *sr = &vbuf[1][s][b * DMK_SUB];
                int32_t pk = 0, lvl = mg[b] < 32768 ? (p->level * mg[b]) >> 15 : p->level;
                int32_t gl1 = p->gl, gr1 = p->gr, lv1 = 32768, gl0, gr0, lv0, mod;
                if (lfo[s].pl < 0) { lfo[s].pl = p->gl; lfo[s].pr = p->gr; }   /* the first block */
                if (p->ltarget == LT_LEVEL) lv1 = 32768 - ((lfo_g[s][b] - lfo_c[s][b]) >> 1);   /* the tremolo: down by its depth */
                if (p->ltarget == LT_PAN) {             /* or the pan, swung either way around PAN */
                    int pn = clampi(p->pan + ((lfo_c[s][b] * 64) >> 15), 0, 127);
                    gl1 = T_PAN[127 - pn]; gr1 = T_PAN[pn];
                }
                lv0 = lfo[s].lv; gl0 = lfo[s].pl; gr0 = lfo[s].pr;   /* from where the last block left them: glided */
                mod = lv0 != 32768 || lv1 != 32768 || gl0 != gl1 || gr0 != gr1;
                lfo[s].lv = lv1; lfo[s].pl = gl1; lfo[s].pr = gr1;
                /* each side held under twice full scale before its gain (to 32768), and after it (the limiter bends it
                 * anyway), so the products stay in 32 bits: a chain past full at full level wrapped into a click */
                if (mod) for (i = 0; i < DMK_SUB; i++) {   /* the level and the pan, glided across the block */
                    int32_t xl = clampi((clampi(sl[i], -65535, 65535) * lvl) >> 14, -65535, 65535);
                    int32_t xr = clampi((clampi(sr[i], -65535, 65535) * lvl) >> 14, -65535, 65535), x;
                    int32_t lv = lv0 + (lv1 - lv0) * i / DMK_SUB;
                    xl = (xl * lv) >> 15; xr = (xr * lv) >> 15;
                    x = (xl + xr) / 2;
                    L[i] += (xl * (gl0 + (gl1 - gl0) * i / DMK_SUB)) >> 15;
                    R[i] += (xr * (gr0 + (gr1 - gr0) * i / DMK_SUB)) >> 15;
                    if (x > pk) pk = x; else if (-x > pk) pk = -x;
                } else for (i = 0; i < DMK_SUB; i++) {      /* (held: the pan where it is, the LFO's too: PAN's own here
                                                           left the LFO's swing heard only on the blocks it stepped) */
                    int32_t xl = clampi((clampi(sl[i], -65535, 65535) * lvl) >> 14, -65535, 65535);
                    int32_t xr = clampi((clampi(sr[i], -65535, 65535) * lvl) >> 14, -65535, 65535), x = (xl + xr) / 2;   /* back up */
                    L[i] += (xl * gl1) >> 15;
                    R[i] += (xr * gr1) >> 15;
                    if (x > pk) pk = x; else if (-x > pk) pk = -x;
                }
                syn_peak[s] = pk > syn_peak[s] ? pk : syn_peak[s] - (syn_peak[s] >> 6);
            }
            for (i = 0; i < DMK_SUB; i++) { gm_x[0][b * DMK_SUB + i] = L[i]; gm_x[1][b * DMK_SUB + i] = R[i]; }
#ifdef DMK_BENCH
            bench_block(DMK_SUB);
#endif
        }
        if (rv_busy(1)) rv_run(1, rv_out[0], rv_out[1]);
        if (par) dmk_par_end(); else if (sp_on || r0) sp_job();
        if (r0) for (i = 0; i < n / 2; i++) { rv_out[0][i] += rv_out1[0][i]; rv_out[1][i] += rv_out1[1][i]; }
        if (sp_on)                                      /* the Space's blocks out, a run's reserve behind */
            for (b = 0; b < nb && spq_o0 != spq_o1; b++, spq_o0++) {
                const int32_t (*q)[RV_ST] = spq_out[spq_o0 & (SP_Q - 1u)];
                for (i = 0; i < RV_ST; i++) { rv_out[0][b * RV_ST + i] += q[0][i]; rv_out[1][b * RV_ST + i] += q[1][i]; }
            }
        if (rv_on || sp_on)                             /* the reverbs and the Space, to the full rate: between two steps,
                                                           half of each */
            for (i = 0; i < n / 2; i++) {
                int32_t a = rv_out[0][i], c = rv_out[1][i];
                gm_x[0][2 * i] += (rv_prev[0] + a) >> 1; gm_x[0][2 * i + 1] += a;
                gm_x[1][2 * i] += (rv_prev[1] + c) >> 1; gm_x[1][2 * i + 1] += c;
                rv_prev[0] = a; rv_prev[1] = c;
            }
        else rv_prev[0] = rv_prev[1] = 0;
#ifdef DMK_METER
        for (i = 0; i < n; i++) { int32_t a = gm_x[0][i], c = gm_x[1][i]; a = a < 0 ? -a : a; c = c < 0 ? -c : c; if (c > a) a = c;
                                  if (a > dmeter.pre_max) dmeter.pre_max = a; dmeter.knee += a > 24575; }
#endif
        gm_nb = nb;                                     /* the mix's COLOUR and MEDIA: a side on each core */
        mrow_plan(&mrow[0], gcol.colour, nb);
        mrow_plan(&mrow[1], gmed.media, nb);
        gm_lr = gp.width == 256 ? lr + at * 2 : 0;
        par = (mrow_busy(&mrow[0]) || mrow_busy(&mrow[1]) || gm_lr) && dmk_par_begin && dmk_par_begin(gm_job);
        gm_side(0);
        if (gm_lr) gm_out(0);
        if (par) dmk_par_end(); else gm_job();
        sys.loud += gm_loud[0] + gm_loud[1]; gm_loud[0] = gm_loud[1] = 0;   /* (ridden down) */
        if (!gm_lr) for (i = 0; i < n; i++) {
            int32_t ol = gm_x[0][i], orr = gm_x[1][i];
            if (gp.width != 256) {                      /* the whole mix's width (Home's Pan row) */
                int32_t m = (ol + orr) / 2, d = mulc(gp.width, ol - orr, 9);
                ol = m + d; orr = m - d;
            }
            lr[(at + i) * 2] = (int16_t)curve(T_LIM, ol);
            lr[(at + i) * 2 + 1] = (int16_t)curve(T_LIM, orr);
        }
        // metronome
        {
            int click = 0, accent = 0;
            metro_take_triggers(&click, &accent);
            if (click) metro_trigger(accent);
            if (metro.active || metro.lp_q15 != 0) {
                for (i = 0; i < n; i++) {
                    int32_t m = metro_sample_q15();
                    int32_t l = (int32_t)lr[(at + i) * 2] + m;
                    int32_t r = (int32_t)lr[(at + i) * 2 + 1] + m;
                    lr[(at + i) * 2] = (int16_t)sat16(l);
                    lr[(at + i) * 2 + 1] = (int16_t)sat16(r);
                }
            }
        }
    }
}

/* the keys play the current synth (dmk_ui.c sets it) */
static int cur_synth;
static void note_on(int n) { note_on_s(cur_synth, n); }
static void note_off(int n) { note_off_s(cur_synth, n); }
