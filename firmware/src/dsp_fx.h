/* MOTION's chorus: two taps swept in quadrature at 7-17 ms, a tone on the wet, mixed into a stereo pair */
static void chorus_block(int sy, const int32_t *x, int32_t *l, int32_t *r)
{
    const synth_t *p = &syn[sy];
    int i, k;
    int32_t depth = 8 + p->ok[0] * 200 / 127, tone = T_OP[64 + p->ok[1] / 2], mix = p->ok[3] * 200;
    uint32_t rate = 9740u + (uint32_t)p->ok[2] * 2300u;
    for (i = 0; i < DMK_SUB; i++) {
        int32_t tap[2];
        ch_buf[sy][fx[sy].cw & (CH_LEN - 1)] = (int16_t)sat16(x[i]);
        fx[sy].clfo += rate;
        for (k = 0; k < 2; k++) {
            int32_t d = 310 * 256 + depth * ((sinp(fx[sy].clfo + (uint32_t)k * 0x40000000u) + 32768) >> 8);
            int32_t pos = (int32_t)(fx[sy].cw << 8) - d, f = pos & 255;
            uint32_t j = (uint32_t)(pos >> 8);
            int32_t y = (ch_buf[sy][j & (CH_LEN - 1)] * (256 - f) + ch_buf[sy][(j + 1) & (CH_LEN - 1)] * f) >> 8;
            fx[sy].chlp[k] = op_step(fx[sy].chlp[k], y, tone);
            tap[k] = fx[sy].chlp[k];
        }
        fx[sy].cw++;
        l[i] = x[i] - ((x[i] * mix) >> 16) + ((tap[0] * mix) >> 15);
        r[i] = x[i] - ((x[i] * mix) >> 16) + ((tap[1] * mix) >> 15);
    }
}

/* ENSEMBLE: the string machine's: three taps of one line at 120 degrees, each swept by a slow sweep (0.3 - 1.5 Hz)
 * and a fast one (4 - 8 Hz) at once, so the three never beat the same way; the sweeps a block at a time, each tap's
 * delay stepped across it. Left and right: the three's middle and their difference, WIDTH apart */
static void ens_block(int sy, const int32_t *x, int32_t *l, int32_t *r)
{
    const synth_t *p = &syn[sy];
    int i, k;
    int32_t as = p->ok[0] * 160, af = p->ok[0] * 20, tone = T_OP[64 + p->ok[1] / 2], w = p->ok[3] * 258, d[3], ds[3];
    fx[sy].eph[0] += (29218u + (uint32_t)p->ok[2] * 920u) * DMK_SUB;
    fx[sy].eph[1] += (389564u + (uint32_t)p->ok[2] * 3067u) * DMK_SUB;
    for (k = 0; k < 3; k++) {
        uint32_t o = (uint32_t)k * 0x55555555u;
        int32_t e = 200 * 256 + ((sinp(fx[sy].eph[0] + o) * as + sinp(fx[sy].eph[1] + o) * af) >> 15);
        d[k] = fx[sy].ed[k]; ds[k] = (e - d[k]) / DMK_SUB; fx[sy].ed[k] = e;
    }
    for (i = 0; i < DMK_SUB; i++) {
        int32_t t[3], c, sd;
        ch_buf[sy][fx[sy].cw & (CH_LEN - 1)] = (int16_t)sat16(x[i]);
        for (k = 0; k < 3; k++) {
            int32_t pos = (int32_t)((fx[sy].cw << 8) - (uint32_t)(d[k] += ds[k])), f = pos & 255;
            uint32_t j = (uint32_t)(pos >> 8);
            t[k] = (ch_buf[sy][j & (CH_LEN - 1)] * (256 - f) + ch_buf[sy][(j + 1) & (CH_LEN - 1)] * f) >> 8;
        }
        fx[sy].cw++;
        c = (t[0] + t[1] + t[2]) * 11 >> 5;             /* (about a third of the three, a little over) */
        sd = mulc(w, t[0] - t[1], 16);                   /* (w under 2^15) */
        fx[sy].chlp[0] = op_step(fx[sy].chlp[0], c + sd, tone);
        fx[sy].chlp[1] = op_step(fx[sy].chlp[1], c - sd, tone);
        l[i] = (((x[i] >> 1) + ((fx[sy].chlp[0] * 7) >> 3)) * 11) >> 3;   /* (x 1.4: as loud as it came in) */
        r[i] = (((x[i] >> 1) + ((fx[sy].chlp[1] * 7) >> 3)) * 11) >> 3;
    }
}

/* the sweep's triangle at q, 0 .. 65534 */
static inline uint32_t tri16(uint32_t q) { uint32_t t = q >> 16; return t < 32768u ? t << 1 : (65535u - t) << 1; }

/* PHASER: the pedal's four all-pass stages, mono as the pedal is (after Felucca's, perform.c, GPL-3.0: its stages, its
 * coefficients, T_PHA); their breaks swept by a triangle around TONE's place (350 Hz .. 2 kHz) by DEPTH (to 4 octaves
 * each way, within 150 Hz .. 4.8 kHz), fed back by RESO (0 .. 0.7); the coefficient a block at a time, at its
 * middle. Out: (dry + all-passed) / 2, its two notches. Each stage clamped (an all-pass overshoots up to 3x on a
 * sharp edge) */
static void phaser_block(int sy, const int32_t *x, int32_t *l, int32_t *r)
{
    const synth_t *p = &syn[sy];
    int i, st;
    int32_t a, fbk = p->ok[3] * 180, cq = (8 * 2048) + p->ok[1] * 16 * 2048 / 127, dsp = p->ok[0] * 16 * 2048 / 127, q;
    int32_t *px = fx[sy].px[0], *py = fx[sy].py[0];
    uint32_t inc = T_LFO[p->ok[2] * 80 / 127];           /* 0.05 .. 2.2 Hz */
    q = cq + mulc(dsp, (int32_t)tri16(fx[sy].clfo + inc / 2u) - 32767, 15);   /* (dsp 2^15 at most) */
    q = clampi(q, 0, 32 * 2048 - 1);
    a = T_PHA[q >> 11] + (((T_PHA[(q >> 11) + 1] - T_PHA[q >> 11]) * (q & 2047)) >> 11);
    fx[sy].clfo += inc;
    for (i = 0; i < DMK_SUB; i++) {
        int32_t t = fx[sy].pfb[0] * fbk, xs = clampi((x[i] + 2) >> 2, -16383, 16383), u, y;
        u = y = xs + ((t + ((t >> 31) & 32767)) >> 15);   /* (towards zero, here and in the stages: rounded, a stage held
                                                           an offset of a sample, a tail on it for ever) */
        ch_buf[sy][fx[sy].cw++ & (CH_LEN - 1)] = (int16_t)sat16(x[i]);   /* (the line kept, for a type after) */
        for (st = 0; st < 4; st++) {                    /* y = a (u - y1) + u1 */
            t = a * (u - py[st]);
            y = clampi(px[st] + ((t + ((t >> 31) & 16383)) >> 14), -65535, 65535);
            px[st] = u;
            py[st] = y;
            u = y;
        }
        fx[sy].pfb[0] = clampi(y, -32767, 32767);
        l[i] = r[i] = (xs + y) * 13 >> 2;               /* (x + y) / 2 * 1.6: x at a quarter above, as loud as it came in */
    }
}

/* FLANGER: a short tape flange (after Felucca's): one line, its delay swept from 0.25 ms to DEPTH's (up to 8 ms) on
 * a squared triangle (longer near the short end, where the comb is widest: the sweep sounds even), the right a quarter
 * behind, fed back by RESO (0 .. 0.85, the sum soft), TONE on the swept copy, a DC blocker on it (one: both read the same
 * line). The delays a block at a time, stepped across it. Out: (dry + swept) / 2 */
static void flanger_block(int sy, const int32_t *x, int32_t *l, int32_t *r)
{
    const synth_t *p = &syn[sy];
    int i, c;
    int32_t fbk = p->ok[3] * 219, tone = T_OP[64 + p->ok[1] / 2], d[2], ds[2];
    uint32_t inc = T_LFO[p->ok[2] * 80 / 127], span = (uint32_t)p->ok[0] * 342u / 127u;
    fx[sy].clfo += inc;
    for (c = 0; c < 2; c++) {
        uint32_t t = tri16(fx[sy].clfo - (uint32_t)c * 0x40000000u);
        int32_t e = (int32_t)((11u << 8) + ((span * ((t * t) >> 16)) >> 8));
        d[c] = fx[sy].ed[c]; ds[c] = (e - d[c]) / DMK_SUB; fx[sy].ed[c] = e;
    }
    for (i = 0; i < DMK_SUB; i++) {
        int32_t v[2], dc;
        for (c = 0; c < 2; c++) {
            int32_t pos = (int32_t)((fx[sy].cw << 8) - (uint32_t)(d[c] += ds[c])), f = pos & 255, y;
            uint32_t j = (uint32_t)(pos >> 8);
            y = (ch_buf[sy][j & (CH_LEN - 1)] * (256 - f) + ch_buf[sy][(j + 1) & (CH_LEN - 1)] * f) >> 8;
            fx[sy].ftl[c] = op_step(fx[sy].ftl[c], y, tone);
            v[c] = fx[sy].ftl[c];
        }
        /* the line at the sound's level, as every type writes it (a type after reads it as it is), the sum soft */
        {
            int32_t t = v[0] * fbk;
            ch_buf[sy][fx[sy].cw++ & (CH_LEN - 1)] = (int16_t)curve(T_LIM, x[i] + ((t + ((t >> 31) & 32767)) >> 15));
        }
        fx[sy].fdc[0] = op_sh(fx[sy].fdc[0], v[0] * 256, 9);
        dc = fx[sy].fdc[0] >> 8;
        l[i] = (x[i] + v[0] - dc) * 5 >> 3;             /* (dry + swept) / 2 * 1.25 */
        r[i] = (x[i] + v[1] - dc) * 5 >> 3;
    }
}

/* TREMOLO's divisions, in thirds of a sixteenth: 1/2, 1/4, 1/4T, 1/8, 1/8T, 1/16, 1/16T (the screen's TREMS) */
#define TREM_N 7
static const uint8_t TREM3[TREM_N] = {24, 12, 8, 6, 4, 3, 2};
/* TREMOLO: the level, or with PAN the two sides against each other, swung by a sine that SHAPE squares (driven into
 * its top, so its edges stay ~1 % of the cycle: no click), at RATE's division of the tempo (dmk_seq keeps it in time
 * with the bars); its gains a block at a time, stepped across it */
static void trem_block(int sy, const int32_t *x, int32_t *l, int32_t *r)
{
    const synth_t *p = &syn[sy];
    int i;
    int32_t d = p->ok[0] * 258, sh = p->ok[1], pan = p->ok[3] * 258, s, m, g, gr, sl, sr;
    fx[sy].tph += fx[sy].tstep;
    s = sinp(fx[sy].tph);
    if (sh) s = clampi(mulc(256 + sh * sh / 4, s, 8), -32767, 32767);
    m = (s + 32767) >> 1;                               /* 0 .. 32767: 0 the trough */
    g = 32768 - (((32768 - m) * d) >> 15);
    gr = g + mulc(pan, (32768 - ((m * d) >> 15)) - g, 15);   /* PAN: the right against the left */
    sl = (g - fx[sy].tg[0]) / DMK_SUB; sr = (gr - fx[sy].tg[1]) / DMK_SUB;
    for (i = 0; i < DMK_SUB; i++) {
        int32_t a = fx[sy].tg[0] + sl * (i + 1), b = fx[sy].tg[1] + sr * (i + 1);
        ch_buf[sy][fx[sy].cw++ & (CH_LEN - 1)] = (int16_t)sat16(x[i]);
        l[i] = mulc(a, x[i], 15);                       /* (the gains 2^15 at most) */
        r[i] = mulc(b, x[i], 15);
    }
    fx[sy].tg[0] = g; fx[sy].tg[1] = gr;
}

static void motion_block(int sy, const int32_t *x, int32_t *l, int32_t *r, int t)
{
    if (t == FO_CHORUS) chorus_block(sy, x, l, r);
    else if (t == FO_ENS) ens_block(sy, x, l, r);
    else if (t == FO_PHASER) phaser_block(sy, x, l, r);
    else if (t == FO_FLANGER) flanger_block(sy, x, l, r);
    else trem_block(sy, x, l, r);
}

/* a later type coming in: its own state from rest (a stale one rings as it fades in); the line is the sound's */
static void fx_enter(int sy, int row, int t)
{
    int c, k;
    if (row == 1 && t >= FM_VINYL) {
        fx[sy].vlp[0] = fx[sy].vlp[1] = fx[sy].vrm[0] = fx[sy].vrm[1] = 0;
        fx[sy].rhp[0] = fx[sy].rhp[1] = fx[sy].rlp[0] = fx[sy].rlp[1] = fx[sy].rlp[2] = fx[sy].rlp[3] = 0;
        fx[sy].agc = 0; fx[sy].agc_g = 256; fx[sy].mcrk = 0; fx[sy].md = (t == FM_DICTA ? 150 : 200) << 8;
        fx[sy].nfl = fx[sy].ng = 0;
    } else if (row == 0 && t >= FC_WARM) {
        fx[sy].wlo = fx[sy].wpre = fx[sy].wtl = fx[sy].wdc = fx[sy].dpre = fx[sy].clp = fx[sy].dfi = fx[sy].dfo = 0;
        fx[sy].dg = 64;
    } else if (row == 2 && t >= FO_ENS) {
        for (c = 0; c < 2; c++) {
            for (k = 0; k < 4; k++) fx[sy].px[c][k] = fx[sy].py[c][k] = 0;
            fx[sy].pfb[c] = fx[sy].fdc[c] = fx[sy].ftl[c] = fx[sy].chlp[c] = 0;
            fx[sy].tg[c] = 32768;
        }
        for (k = 0; k < 3; k++) fx[sy].ed[k] = t == FO_FLANGER ? 11 << 8 : 200 * 256;
    }
}

/* 8-bit mu-law, the lines' (the delays' and REVERSE's) */
static uint8_t mulaw_enc(int32_t x)
{
    int sign = 0, exp, mask, man;
    if (x < 0) { sign = 0x80; x = -x; }
    if (x > 32635) x = 32635;
    x += 0x84;
    mask = x >> 7;                                      /* its segment, the top bit's place over 7, by halves */
    exp = mask >= 16 ? (mask >= 64 ? (mask >= 128 ? 7 : 6) : (mask >= 32 ? 5 : 4)) : (mask >= 4 ? (mask >= 8 ? 3 : 2) : (mask >= 2 ? 1 : 0));
    man = (x >> (exp + 3)) & 0x0F;
    return (uint8_t)~(sign | (exp << 4) | man);
}

/* ---- each synth's REVERB (the owner's, 2026-10-25: a reverb a track, the shared ones gone; light enough for three
 * at once). Its own line memory at half rate, 4096 samples (186 ms), that each type lays its lines and all-passes in;
 * one place runs down through it a step at a time and every line moves with it (a line is a stretch of the memory,
 * written at its start, read back at its length: after the effects engines' single delay memory). ROOM and HALL: four
 * lines mixed by a 4 x 4 Hadamard over 2 (lossless, adds only) behind input all-passes, each line damped by TONE and
 * given the gain that loses 60 dB in SIZE's time; HALL's lines longer, two of them swept slowly by MOD. PLATE:
 * Dattorro's figure of eight (two halves, each a swept all-pass, a line, TONE's damping, an all-pass, a line, into the
 * other half through the decay) behind an input all-pass, at a sixth of his lengths, read out at his taps. SPRING:
 * a spring, a loop of a line, TONE's low-pass, the decay, a low cut and eight stretched all-passes ((a + z^-2) /
 * (1 + a z^-2), after Valimaki, Parker and Abel: the chirp, more of it each time round; DRIP is a), read by two
 * pickups, wobbling. Every product that goes round a loop keeps its remainder (or, in an all-pass, rounds towards
 * zero), so a tail decays as it should down to exact silence (floors would hold an offset and a hum for ever); a tail
 * at a few samples with nothing coming in sleeps, none of its work run. A block (8 steps) at a time, its state in
 * hand */
#define RV_MEM 4096u
#define RV_MASK (RV_MEM - 1u)
#define RV_SW 8                                         /* a swept line's reach, samples either way */
#define RV_SLEEP 8192u                                  /* steps with no input and the tail at a few samples: asleep */
#define RV_ST (DMK_SUB / 2)                             /* steps a block */
static int16_t rv_mem[DMK_SYNTHS][RV_MEM] POOL;
typedef struct {
    uint32_t w;                                         /* the place, down a step at a time */
    int32_t hp, he;                                     /* the input's low cut, its step's remainder */
    int32_t lp[4], le[4], ge[4];                        /* the damping one-poles and their remainders; the decays' */
    int32_t sh, se;                                     /* SPRING: its low cut */
    int32_t ap[2][9];                                   /* SPRING: its chain, two steps of it (z^-2) */
    int32_t x4;                                         /* PLATE: the second half's end, into the first */
    int32_t gin, g;                                     /* the way in where the last block ended; the type's share, Q15 */
    int32_t sw[2];                                      /* the sweeps' places, Q8 samples */
    uint32_t ph[2];                                     /* their phases */
    int16_t lg[4];                                      /* each line's decay gain, Q15 (PLATE: a half's; SPRING: its loop's) */
    uint16_t quiet;
    uint8_t cur, gty, gsz;                              /* the type running; the type and SIZE (+ 1) lg is for */
} rvs_t;
static rvs_t rvs[DMK_SYNTHS];

/* the layouts, in half-rate steps: each stretch's start in the memory, its length (a line's stretch is a step longer,
 * a swept one 2 RV_SW + 2) */
static const uint16_t RM_AP[2] = {47, 113}, RM_APB[2] = {0, 48};              /* ROOM: lines of 13 .. 23 ms */
static const uint16_t RM_L[4] = {293, 359, 433, 503}, RM_B[4] = {162, 456, 816, 1250};
static const uint16_t HL_AP[2] = {131, 199}, HL_APB[2] = {0, 132};            /* HALL: 32 .. 47 ms, 2 and 4 swept */
static const uint16_t HL_L[4] = {709, 811, 919, 1031}, HL_B[4] = {332, 1059, 1888, 2825};
#define PL_AP 140u                                      /* PLATE: an all-pass in (0.75), then the halves: a swept */
static const uint16_t PL_L[8] = {112, 742, 300, 620, 151, 703, 443, 527};   /* all-pass, a line, an all-pass, a line */
static const uint16_t PL_B[8] = {141, 271, 1014, 1315, 1936, 2105, 2809, 3253};
#define SP_L 873u                                       /* SPRING: 40 ms round */
/* SIZE's time to lose 60 dB: 0.25 .. 3 s (ROOM), 0.6 .. 9 (PLATE), 0.5 .. 5 (SPRING), 1 .. 16 (HALL): 3 log2(10) /
 * (22050 the shortest), Q16 a step; log2 of the longest over it, Q16. A loop of L steps: g = 2^-(L k 2^-(SIZE span)) */
static const uint8_t RV_K[RV_N] = {0, 118, 49, 59, 30};
static const uint32_t RV_SPAN[RV_N] = {0, 234947, 256036, 217706, 262144};
/* each type's input (a shift: the lines' headroom) and output (Q8), so each sits about as loud as the others */
static const uint8_t RV_IN[RV_N] = {0, 2, 2, 2, 3};
static const uint16_t RV_OUT[RV_N] = {0, 155, 155, 338, 184};

/* a * g / 2^15, towards zero (g Q15; |a| < 65536): the all-passes' (lossless: no growth from them) */
static inline int32_t mz15(int32_t a, int32_t g) { int32_t t = a * g; return (t + ((t >> 31) & 32767)) >> 15; }
/* a * g / 2^15 with the step's remainder kept in *e: a loop's decay (rounded either way it has a dead band, a tail
 * stuck at a few samples; towards zero it dies early, the last 30 dB in a second; with the remainder carried it decays
 * as it should all the way down, and 0 stays 0). |a * g| < 2^31 - 2^15 */
static inline int32_t mr15(int32_t a, int32_t g, int32_t *e) { int32_t t = a * g + *e; *e = t & 32767; return t >> 15; }
/* a one-pole low-pass of x (|x| < 32768), its step's remainder kept (no dead band: it reaches x, and 0) */
static inline int32_t rv_lp(int32_t *lp, int32_t *le, int32_t x, int32_t c)
{
    int32_t e = (x - *lp) * c + *le;
    *lp += e >> 15;
    *le = e & 32767;
    return *lp;
}
/* an all-pass of d steps whose stretch starts at at, coefficient a (Q15): v = x + a v(d back), out v(d back) - a v */
static inline int32_t rv_ap(int16_t *m, uint32_t at, uint32_t d, int32_t x, int32_t a)
{
    int32_t z = m[(at + d) & RV_MASK], v = sat16(x + mz15(z, a));
    m[at & RV_MASK] = (int16_t)v;
    return z - mz15(v, a);
}
/* the stretch at at read d + RV_SW + sw (Q8, |sw| <= RV_SW steps) back, between two samples (rounded: a floor here
 * goes round the loop, an offset of a few samples' worth) */
static inline int32_t rv_rd(const int16_t *m, uint32_t at, uint32_t d, int32_t sw)
{
    uint32_t q = (uint32_t)((int32_t)((d + RV_SW) * 256u) + sw), i = at + (q >> 8);
    int32_t a = m[i & RV_MASK], b = m[(i + 1u) & RV_MASK];
    return a + (((b - a) * (int32_t)(q & 255u) + 128) >> 8);
}
/* the same all-pass with its delay swept */
static inline int32_t rv_ap_sw(int16_t *m, uint32_t at, uint32_t d, int32_t sw, int32_t x, int32_t a)
{
    int32_t z = rv_rd(m, at, d, sw), v = sat16(x + mz15(z, a));
    m[at & RV_MASK] = (int16_t)v;
    return z - mz15(v, a);
}
/* 2^-x, x Q16: Q16 */
static uint32_t exp2n(uint32_t x)
{
    uint32_t i = x >> 16, j = (x >> 10) & 63u, r = x & 1023u, v;
    if (i > 16u) return 0;
    v = T_EXP2[j] - (((T_EXP2[j] - T_EXP2[j + 1]) * r) >> 10);
    return v >> i;
}
/* the decay gains for type t at SIZE sz: each line's own, so all lose 60 dB in the same time */
DMK_SMALL static void rv_gains(rvs_t *r, int t, int sz)
{
    static const uint16_t PLH = 112 + 742 + 300 + 620;  /* (PLATE: a half's length, round which the decay is taken) */
    uint32_t q = exp2n((uint32_t)sz * RV_SPAN[t] / 127u), g;
    int k;
    for (k = 0; k < 4; k++) {
        uint32_t len = t == RV_ROOM ? RM_L[k] : t == RV_HALL ? HL_L[k] : t == RV_PLATE ? PLH : SP_L;
        g = exp2n(mulu16(len * RV_K[t], q)) >> 1;
        r->lg[k] = (int16_t)(g > 32600u ? 32600u : g);
    }
    r->gty = (uint8_t)t; r->gsz = (uint8_t)(sz + 1);
}
/* the sweeps, a block at a time (slow: held between): two sines, depth d (Q8 samples), at two rates (a step's) */
static void rv_sweep(rvs_t *r, int32_t d, uint32_t f0, uint32_t f1)
{
    r->ph[0] += f0 * RV_ST; r->ph[1] += f1 * RV_ST;
    r->sw[0] = (sinp(r->ph[0]) * d) >> 15;
    r->sw[1] = (sinp(r->ph[1]) * d) >> 15;
}

/* ROOM and HALL, a block: the input through two all-passes (ag0, ag1); the four lines, damped, mixed, each through
 * its decay (the Hadamard's half in it), the input in with alternate signs; out the lines in two pairs */
static inline __attribute__((always_inline)) void rv_fdn(rvs_t *r, int16_t *m, const uint16_t *L, const uint16_t *B, const uint16_t *AD, const uint16_t *AB,
                   int32_t ag0, int32_t ag1, int swept, const int32_t *x, int32_t c, int32_t *yl, int32_t *yr)
{
    uint32_t w = r->w;
    int32_t lp[4], le[4], ge[4], g[4], sw0 = r->sw[0], sw1 = r->sw[1];
    int i, k;
    for (k = 0; k < 4; k++) { lp[k] = r->lp[k]; le[k] = r->le[k]; ge[k] = r->ge[k]; g[k] = r->lg[k] >> 1; }
    for (i = 0; i < RV_ST; i++, w--) {
        int32_t u[4], s[4], xi = x[i];
        xi = rv_ap(m, w + AB[0], AD[0], xi, ag0);
        xi = rv_ap(m, w + AB[1], AD[1], xi, ag1);
        u[0] = rv_lp(&lp[0], &le[0], m[(w + B[0] + L[0]) & RV_MASK], c);
        u[1] = rv_lp(&lp[1], &le[1], swept ? rv_rd(m, w + B[1], L[1], sw0) : m[(w + B[1] + L[1]) & RV_MASK], c);
        u[2] = rv_lp(&lp[2], &le[2], m[(w + B[2] + L[2]) & RV_MASK], c);
        u[3] = rv_lp(&lp[3], &le[3], swept ? rv_rd(m, w + B[3], L[3], sw1) : m[(w + B[3] + L[3]) & RV_MASK], c);
        s[0] = u[0] + u[1] + u[2] + u[3]; s[1] = u[0] - u[1] + u[2] - u[3];
        s[2] = u[0] + u[1] - u[2] - u[3]; s[3] = u[0] - u[1] - u[2] + u[3];
        for (k = 0; k < 4; k++) {                       /* (the half in the gain: Q14 over 2^15) */
            int32_t v = mr15(s[k], g[k], &ge[k]) + (k & 1 ? -xi : xi);
            METER(dmeter.sat_rv += v > 32767 || v < -32768);
            m[(w + B[k]) & RV_MASK] = (int16_t)sat16(v);
        }
        yl[i] = u[0] + u[2]; yr[i] = u[1] + u[3];
    }
    for (k = 0; k < 4; k++) { r->lp[k] = lp[k]; r->le[k] = le[k]; r->ge[k] = ge[k]; }
    r->w = w;
}
#define RVM(b, d) m[(w + (uint32_t)(b) + (uint32_t)(d)) & RV_MASK]
static void rv_plate(rvs_t *r, int16_t *m, const synth_t *p, const int32_t *x, int32_t *yl, int32_t *yr)
{
    uint32_t w = r->w;
    int32_t c = p->rdamp, g = r->lg[0], x4 = r->x4, lp0 = r->lp[0], le0 = r->le[0], lp1 = r->lp[1], le1 = r->le[1];
    int32_t ge0 = r->ge[0], ge1 = r->ge[1], sw0, sw1;
    int i;
    rv_sweep(r, p->rx * (RV_SW * 256) / 127, 155830u, 116872u);  /* MOD: the halves' first all-passes, 0.8 and 0.6 Hz */
    sw0 = r->sw[0]; sw1 = r->sw[1];
    for (i = 0; i < RV_ST; i++, w--) {
        int32_t xi = x[i], a, b;
        xi = rv_ap(m, w, PL_AP, xi, 24576);
        a = xi + mr15(x4, g, &ge0);                     /* the first half, from the second's end */
        a = rv_ap_sw(m, w + PL_B[0], PL_L[0], sw0, a, 22938);   /* 0.7 */
        RVM(PL_B[1], 0) = (int16_t)sat16(a);
        a = rv_lp(&lp0, &le0, RVM(PL_B[1], PL_L[1]), c);
        a = rv_ap(m, w + PL_B[2], PL_L[2], a, 16384);   /* 0.5 */
        RVM(PL_B[3], 0) = (int16_t)sat16(a);
        b = xi + mr15(RVM(PL_B[3], PL_L[3]), g, &ge1); /* the second, from the first's */
        b = rv_ap_sw(m, w + PL_B[4], PL_L[4], sw1, b, 22938);
        RVM(PL_B[5], 0) = (int16_t)sat16(b);
        b = rv_lp(&lp1, &le1, RVM(PL_B[5], PL_L[5]), c);
        b = rv_ap(m, w + PL_B[6], PL_L[6], b, 16384);
        RVM(PL_B[7], 0) = (int16_t)sat16(b);
        x4 = RVM(PL_B[7], PL_L[7]);
        /* his taps, at a sixth: the left from the second half and the first's line, the right the other way */
        yl[i] = RVM(PL_B[5], 44) + RVM(PL_B[5], 497) - RVM(PL_B[6], 319);
        yr[i] = RVM(PL_B[1], 59) + RVM(PL_B[1], 606) - RVM(PL_B[2], 205);
    }
    r->x4 = x4; r->lp[0] = lp0; r->le[0] = le0; r->lp[1] = lp1; r->le[1] = le1; r->ge[0] = ge0; r->ge[1] = ge1;
    r->w = w;
}
static void rv_spring(rvs_t *r, int16_t *m, const synth_t *p, const int32_t *x, int32_t *yl, int32_t *yr)
{
    uint32_t w = r->w;
    int32_t a = 1843 + p->rx * 9, c = p->rdamp, g = r->lg[0];   /* DRIP: the all-passes' a, 0.45 .. 0.73 (Q12; past, it rings) */
    int32_t lp = r->lp[0], le = r->le[0], ge = r->ge[0], sh = r->sh, se = r->se;
    int i, k;
    rv_sweep(r, 384, 63371u, 87720u);                   /* the pickups' wobble, 1.5 samples, 0.33 and 0.45 Hz */
    for (i = 0; i < RV_ST; i++, w--) {
        int32_t v = RVM(0, SP_L), e, pz, *st = r->ap[w & 1u];
        v = mr15(rv_lp(&lp, &le, v, c), g, &ge) + x[i];
        e = (v - sh) * 1400 + se;                       /* a low cut, ~150 Hz: a spring carries little bass */
        sh += e >> 15; se = e & 32767;
        v -= sh;
        pz = st[0]; st[0] = v;                          /* each stage: a (x - y 2 back) + x 2 back, towards zero */
        for (k = 1; k <= 8; k++) {
            int32_t t = (v - st[k]) * a, o = st[k];
            v = ((t + ((t >> 31) & 4095)) >> 12) + pz;
            pz = o; st[k] = v;
        }
        RVM(0, 0) = (int16_t)sat16(v);
        yl[i] = rv_rd(m, w, SP_L / 2u - RV_SW, r->sw[0]);   /* the pickups: half way, three quarters */
        yr[i] = rv_rd(m, w, SP_L * 3u / 4u - RV_SW, r->sw[1]);
    }
    r->lp[0] = lp; r->le[0] = le; r->ge[0] = ge; r->sh = sh; r->se = se;
    r->w = w;
}
#undef RVM

/* a synth's reverb silent: its lines and its state (its type, its share and its way in kept) */
DMK_SMALL static void rv_clear(int s)
{
    rvs_t *r = &rvs[s];
    uint8_t cur = r->cur, *z = (uint8_t *)r;
    int32_t g = r->g, gin = r->gin;
    uint32_t i;
    for (i = 0; i < RV_MEM; i++) rv_mem[s][i] = 0;
    for (i = 0; i < sizeof *r; i++) z[i] = 0;
    r->cur = cur; r->g = g; r->gin = gin;
}

/* the reverbs, a run at a time: each synth's way in from its chain (vbuf, as the mix takes it: its level, the song's
 * fade, the LFO's, its AMOUNT: rv_gb, set before), two samples into each step; out, added at half rate to out_l and
 * out_r (rv_out: the three's sum; the mix takes it to the full rate, the sample between two steps half of each). A
 * synth's own state only, so they run on either core */
static int32_t rv_out[2][VB_MAX / 2], rv_prev[2];
static int32_t rv_gb[DMK_SYNTHS][VB_MAX / DMK_SUB];
static int rv_nb;
static void rv_run(int s, int32_t *out_l, int32_t *out_r)
{
    rvs_t *r = &rvs[s];
    const synth_t *p = &syn[s];
    int16_t *m = rv_mem[s];
    int b, i, want = p->rtype < RV_N ? p->rtype : RV_OFF;
    for (b = 0; b < rv_nb; b++) {
        const int32_t *sl = &vbuf[0][s][b * DMK_SUB], *sr = &vbuf[1][s][b * DMK_SUB];
        int32_t g0, g1, gi0 = r->gin, gi1 = rv_gb[s][b], x[RV_ST], yl[RV_ST], yr[RV_ST];
        int t;
        if (want != r->cur && !r->cur) { r->cur = (uint8_t)want; rv_clear(s); r->g = 0; }   /* from off: in, from silence */
        g0 = r->g; g1 = clampi(g0 + (want != r->cur ? -XG_STEP : XG_STEP), 0, 32768);
        r->g = g1; r->gin = gi1;
        t = r->cur;
        if (t && r->quiet >= RV_SLEEP) {                /* asleep: woken by any sound coming in */
            int wake = 0;
            if (gi0 | gi1) for (i = 0; i < DMK_SUB && !wake; i++) wake = sl[i] || sr[i];
            if (wake) r->quiet = 0; else t = RV_OFF;
        }
        if (t) {
            int32_t hp = r->hp, he = r->he, any = 0, loud = 0, gs, gd;
            int sh = RV_IN[t];
            int32_t *ol = &out_l[b * RV_ST], *orr = &out_r[b * RV_ST];
            if (r->gty != t || r->gsz != p->rsize + 1) rv_gains(r, t, p->rsize);
            for (i = 0; i < RV_ST; i++) {               /* in: the two samples' mid, through the way in (glided) */
                int32_t mm = clampi((sl[2 * i] + sr[2 * i] + sl[2 * i + 1] + sr[2 * i + 1]) >> 2, -65535, 65535);
                int32_t gi = gi0 + (((gi1 - gi0) * (i + 1)) >> 3), v, e;
                v = ((mm * gi) >> 14) >> sh;
                e = (v - hp) * 940 + he;                /* a low cut at ~100 Hz: no boom in a tail */
                hp += e >> 15; he = e & 32767;
                x[i] = v - hp; any |= x[i];
            }
            r->hp = hp; r->he = he;
            if (t == RV_ROOM) {                         /* DIFFUSE: 0.3 (a few echoes: a small box) .. 0.75 (smooth) */
                int32_t a = 9830 + p->rx * 115;
                rv_fdn(r, m, RM_L, RM_B, RM_AP, RM_APB, a, a, 0, x, p->rdamp, yl, yr);
            } else if (t == RV_HALL) {                  /* MOD: to RV_SW either way, 0.37 and 0.53 Hz */
                rv_sweep(r, p->rx * (RV_SW * 256) / 127, 72073u, 103236u);
                rv_fdn(r, m, HL_L, HL_B, HL_AP, HL_APB, 20316, 18022, 1, x, p->rdamp, yl, yr);   /* (0.62, 0.55) */
            } else if (t == RV_PLATE) rv_plate(r, m, p, x, yl, yr);
            else rv_spring(r, m, p, x, yl, yr);
            /* out: the type's level and its share, glided across the block */
            gs = (RV_OUT[t] * g0) >> 12; gd = (((RV_OUT[t] * g1) >> 12) - gs) / RV_ST;
            for (i = 0; i < RV_ST; i++) {
                int32_t a = yl[i], c = yr[i];
                loud |= (uint32_t)(a + 3) > 6u || (uint32_t)(c + 3) > 6u;
                gs += gd;
                ol[i] += (a * gs) >> 11; orr[i] += (c * gs) >> 11;
            }
            if (!any && !loud) { r->quiet = (uint16_t)(r->quiet + RV_ST > RV_SLEEP ? RV_SLEEP : r->quiet + RV_ST); }
            else r->quiet = 0;
        }
        if (want != r->cur && !g1) { r->cur = (uint8_t)want; if (want) rv_clear(s); }   /* out: the new type, from silence */
    }
}
static int rv_busy(int s) { return rvs[s].cur || syn[s].rtype; }

#include "dsp_fx_reverb.h"