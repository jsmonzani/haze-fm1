/* ---- the SPACE (the owner's, 2026-10-26: "Space will contain the huge different reverbs in global", on GLO only, as
 * cheap as it can be): one tank that all three synths send to (each FX Sends row's first knob, Home's Space row), at
 * half rate, the second core's job. The shared verbs of before 0.4.17 back as its types, on one engine and made safe:
 * the input through four all-passes into Dattorro's figure of eight at full size (two halves, each a swept all-pass, a
 * line, TONE's damping, an all-pass, a line, into the other half through the decay; the reverbs a track's PLATE is it
 * at a sixth), its SIZE the decay of the type's range, its MOD the sweep. HALL to 21 s, swept a little; SPACE to two
 * minutes, wider; HAZE deep and slow, darker; BLOOM the hall fed through a swell (a slow follower over a fast one: a
 * new sound rises into the space); LOFI held at 11 kHz into the tank, kept at fewer bits in it and out of it, the
 * hall's decay, wowing deep;
 * SHIMMER its sound an octave up fed back in (a pitch shifter: two taps sliding through a short window, crossfaded);
 * REVERSE the sound read backwards in segments into a mid tail; FREEZE nearly lossless, only so much new sound let in
 * (HOLD: all of it held at the top, five minutes). The eight-line network of before cost twice this for the same
 * types, which with three reverbs a track no longer fit. As the reverbs a track are: one memory a place runs down
 * through, every line a stretch of it, every product round the loop with its remainder kept (or, in an all-pass,
 * towards zero), so a tail decays to exact silence and holds no DC (the old ones' bugs gone: FREEZE's damping past
 * one, SHIMMER's DC latched round its octaves, sums past 32 bits) */
#define SP_MEM 16384u
#define SP_MASK (SP_MEM - 1u)
#define SR_LEN 16384u                                   /* REVERSE: 0.74 s of mu-law, read backwards */
#define SH_LEN 1024u                                    /* SHIMMER: the shifter's window, 46 ms (in REVERSE's memory) */
static int16_t sp_mem[SP_MEM];                          /* (in RAM: the pool holds the rest) */
static union { uint8_t b[SR_LEN]; int16_t h[SR_LEN / 2]; } sr POOL;
/* the stretches, in half-rate steps: four all-passes in (0.75, 0.75, 0.625, 0.625); the tank's halves, each a swept
 * all-pass (0.7, its stretch 2 SP_SW + 2 longer), a line, an all-pass (0.5), a line: Dattorro's lengths at 0.7 */
static const uint16_t FD_AL[4] = {142, 107, 379, 277}, FD_AB[4] = {0, 143, 251, 631};
static const int16_t FD_AG[4] = {24576, 24576, 20480, 20480};
#define SP_SW 32                                        /* a swept all-pass's reach, steps either way */
static const uint16_t TK_L[8] = {470, 3117, 1260, 2604, 636, 2952, 1859, 2214};
static const uint16_t TK_B[8] = {909, 1445, 4563, 5824, 8429, 9131, 12084, 13944};
static struct {
    uint32_t w, ph[2], rvw, rva, shf;                   /* the place; the sweeps; REVERSE's write (SHIMMER's) and its heads'
                                                           age; the shift */
    int32_t hp, he, lp[2], le[2], ge[2], xb, sw[2];     /* the low cut in; the damping and the decays' remainders; the
                                                           second half's end, into the first; the sweeps (Q8) */
    int32_t fast, slow, hold, sfb, shs, she, shp;       /* BLOOM's followers; LOFI's held; SHIMMER's way in, its low cut */
    int32_t g;                                          /* the type's share, Q15 */
    uint16_t quiet;
    uint8_t cur, half;
} sps;
static int32_t sp_gb[DMK_SYNTHS][VB_MAX / DMK_SUB];     /* each synth's way in a block: its level, the fade, the LFO's
                                                           tremolo, its send (Q15), set before the job */
/* its queues, a block (eight steps) a row: the sends in, a run late; out, a run's reserve ahead (so any run's length
 * finds its blocks there), the latency a run's at most (5.8 ms, as the shared verb's was) */
#define SP_Q 32u
static int32_t spq_in[SP_Q][RV_ST] POOL, spq_out[SP_Q][2][RV_ST] POOL;
static uint32_t spq_i0, spq_i1, spq_o0, spq_o1;          /* in: read, written; out: read, written (counts, mod SP_Q) */
static uint8_t sp_live;                                 /* the queues running: the Space on, or fading out */
static int32_t sp_gcur = 256;                           /* the running type's level (Q8): the new type's took the old's
                                                           fading tail up to 3x (a step: a click) */
static uint8_t sp_tail_left;                            /* runs its queue is still read out after it stops (its last
                                                           run's half of the fade was dropped: a step to silence) */
static int sp_nb;

/* a tank half's decay, a * g / 2^15: the remainder kept (in *e), so a tail decays as it should; at the last few
 * samples' worth towards zero, so it ends (the all-passes pass a sample of one on as it is: the remainders' own noise
 * went round for ever in the near-lossless ones) */
static inline int32_t sp_dec(int32_t a, int32_t g, int32_t *e)
{
    if (a < 16 && a > -16) { *e = 0; return mz15(a, g); }
    return mr15(a, g, e);
}
static inline int32_t sp_ap(int16_t *m, uint32_t at, uint32_t d, int32_t x, int32_t a)
{
    int32_t z = m[(at + d) & SP_MASK], v = sat16(x + mz15(z, a));
    m[at & SP_MASK] = (int16_t)v;
    return z - mz15(v, a);
}
static inline int32_t sp_ap_sw(int16_t *m, uint32_t at, uint32_t d, int32_t sw, int32_t x, int32_t a)
{
    uint32_t q = (uint32_t)((int32_t)((d + SP_SW) * 256u) + sw), i = at + (q >> 8);
    int32_t z = m[i & SP_MASK], v;
    z += ((m[(i + 1u) & SP_MASK] - z) * (int32_t)(q & 255u) + 128) >> 8;
    v = sat16(x + mz15(z, a));
    m[at & SP_MASK] = (int16_t)v;
    return z - mz15(v, a);
}
/* REVERSE: the sound in, read by two heads from each segment's end back to its start, half a segment apart, each
 * faded in and out (triangles summing to one) */
static inline int32_t sp_reverse(int32_t x)
{
    int32_t s = 0, len = gp.srlen, k;
    if (sps.rva >= (uint32_t)len) sps.rva = 0;          /* (LENGTH turned shorter) */
    sr.b[sps.rvw] = mulaw_enc(curve(T_SAT, x));
    for (k = 0; k < 2; k++) {
        int32_t a = (int32_t)sps.rva + (k ? len / 2 : 0), g;
        if (a >= len) a -= len;
        g = ((a < len / 2 ? a : len - a) * gp.srinv) >> 8;   /* to 32768 half way */
        s += (T_MULAW[sr.b[(sps.rvw - 2u * (uint32_t)a) & (SR_LEN - 1u)]] * g) >> 15;
    }
    if (++sps.rva >= (uint32_t)len) sps.rva = 0;
    sps.rvw = (sps.rvw + 1u) & (SR_LEN - 1u);
    return s;
}
/* SHIMMER: the tank's last output an octave up (two taps reading its window twice as fast), its lows cut (~150 Hz,
 * the remainder kept: no DC goes round the octaves), its top softened, added in by SHINE */
static inline int32_t sp_shimmer(int32_t x)
{
    int32_t s = 0, e, v, k;
    sr.h[sps.rvw & (SH_LEN - 1u)] = (int16_t)sat16(sps.sfb);
    for (k = 0; k < 2; k++) {
        int32_t d = (int32_t)SH_LEN - 1 - (int32_t)((sps.shf + (k ? SH_LEN / 2u : 0u)) & (SH_LEN - 1u));
        int32_t g = (d < (int32_t)SH_LEN / 2 ? d : (int32_t)SH_LEN - d) * (65536 / (int32_t)SH_LEN);
        s += (sr.h[(sps.rvw - (uint32_t)d) & (SH_LEN - 1u)] * g) >> 15;
    }
    sps.rvw++; sps.shf++;
    e = (s - sps.shs) * 1400 + sps.she; sps.shs += e >> 15; sps.she = e & 32767;
    s -= sps.shs;
    v = (s + sps.shp) / 2; sps.shp = s;
    return x + ((v * gp.sshine) >> 15);
}
#define TKM(k, d) m[(w + TK_B[k] + (uint32_t)(d)) & SP_MASK]
#define TKQ(v) (lofi ? ((v) < 0 ? -(-(v) & ~7) : (v) & ~7) : (v))   /* (LOFI: fewer bits kept, towards zero) */
/* a block (eight steps) of type t: its way in (in: the sends' sum a step, at the mix's level), the type's own, the
 * all-passes, the tank; out to ol, orr at the type's level, its return and its share glided from g0 to g1 */
#define SP_IN 2                                         /* the way in down, the way out up (bits): the tank's headroom */
static void sp_block(int t, const int32_t *in, int32_t *ol, int32_t *orr, int32_t g0, int32_t g1)
{
    int16_t *m = sp_mem;
    uint32_t w = sps.w;
    int32_t yl[RV_ST], yr[RV_ST], damp = gp.sdamp, ga = gp.sga, gb = gp.sgb, hp = sps.hp, he = sps.he, bg = 32768;
    int32_t lpa = sps.lp[0], lea = sps.le[0], lpb = sps.lp[1], leb = sps.le[1], gea = sps.ge[0], geb = sps.ge[1], xb = sps.xb;
    int32_t any = 0, loud = 0, gq = (sp_gcur * gp.sret) >> 8, gs, gd, sw0, sw1;
    int i, k, lofi = t == SP_LOFI;
    sps.ph[0] += gp.srate * RV_ST; sps.ph[1] += (gp.srate + (gp.srate >> 2)) * RV_ST;   /* the sweeps, a block at a time */
    sw0 = (sinp(sps.ph[0]) * gp.smod) >> 15; sw1 = (sinp(sps.ph[1]) * gp.smod) >> 15;
    if (t == SP_BLOOM) {                                /* the swell's gain this block: the slow over the fast */
        int32_t sn = sps.slow >> 8 > 32767 ? 32767 : sps.slow >> 8, f = sps.fast >> 8;
        bg = f > 0 ? (sn << 15) / (f + 1) : 32768;
        if (bg > 32768) bg = 32768;
    }
    for (i = 0; i < RV_ST; i++, w--) {
        int32_t x = clampi(in[i] >> (1 + SP_IN), -32767, 32767), e, a, b;   /* (halved: the lines' headroom at every knob's top) */
        e = (x - hp) * 470 + he; hp += e >> 15; he = e & 32767;   /* a low cut, ~50 Hz: no boom building up */
        x -= hp;
        any |= x;
        if (t == SP_REVERSE) x = sp_reverse(x);
        else if (t == SP_SHIMMER) x = sp_shimmer(x);
        else if (t == SP_FREEZE) x = (x * gp.sgin) >> 15;
        else if (lofi) { if ((sps.half ^= 1)) sps.hold = x; x = sps.hold; }
        else if (t == SP_BLOOM) {
            int32_t ax = (x < 0 ? -x : x) << 8;
            sps.fast += ax > sps.fast ? (ax - sps.fast) >> 4 : -(sps.fast >> 12) - (sps.fast > 0);
            sps.slow += ax > sps.slow ? (ax - sps.slow) >> 14 : -(sps.slow >> 16) - (sps.slow > 0);
            x = (x * bg) >> 15;
        }
        for (k = 0; k < 4; k++) x = sp_ap(m, w + FD_AB[k], FD_AL[k], x, FD_AG[k]);
        a = x + sp_dec(xb, ga, &gea);                   /* the first half, from the second's end */
        a = sp_ap_sw(m, w + TK_B[0], TK_L[0], sw0, a, 22938);
        TKM(1, 0) = (int16_t)sat16(TKQ(a));
        a = rv_lp(&lpa, &lea, TKM(1, TK_L[1]), damp);
        a = sp_ap(m, w + TK_B[2], TK_L[2], a, 16384);
        TKM(3, 0) = (int16_t)sat16(TKQ(a));
        b = x + sp_dec(TKM(3, TK_L[3]), gb, &geb);      /* the second, from the first's */
        b = sp_ap_sw(m, w + TK_B[4], TK_L[4], sw1, b, 22938);
        TKM(5, 0) = (int16_t)sat16(TKQ(b));
        b = rv_lp(&lpb, &leb, TKM(5, TK_L[5]), damp);
        b = sp_ap(m, w + TK_B[6], TK_L[6], b, 16384);
        TKM(7, 0) = (int16_t)sat16(TKQ(b));
        xb = TKM(7, TK_L[7]);
        METER(dmeter.sat_sp += a > 32767 || a < -32768 || b > 32767 || b < -32768);
        /* his taps, at 0.7: the left from the second half's lines and the first's, the right the other way */
        yl[i] = TKM(5, 186) + TKM(5, 2082) - TKM(6, 1339) + TKM(7, 1397) - TKM(1, 1393) - TKM(2, 131) - TKM(3, 746);
        yr[i] = TKM(1, 247) + TKM(1, 2539) - TKM(2, 860) + TKM(3, 1871) - TKM(5, 1478) - TKM(6, 235) - TKM(7, 85);
        sps.sfb = (yl[i] + yr[i]) / 8;                  /* (SHIMMER's: the sound to shift) */
    }
    sps.lp[0] = lpa; sps.le[0] = lea; sps.lp[1] = lpb; sps.le[1] = leb; sps.ge[0] = gea; sps.ge[1] = geb; sps.xb = xb;
    sps.hp = hp; sps.he = he; sps.w = w;
    gs = mulc(g0, gq, 15); gd = (mulc(g1, gq, 15) - gs) / RV_ST;   /* (g0, g1 2^15 at most) */
    for (i = 0; i < RV_ST; i++) {                       /* (in 64 bits: seven taps at full, the return up) */
        int32_t p, c;
        loud |= (uint32_t)(yl[i] + 3) > 6u || (uint32_t)(yr[i] + 3) > 6u;
        gs += gd;
        if (lofi) { yl[i] = TKQ(yl[i]); yr[i] = TKQ(yr[i]); }   /* out at fewer bits too: the tank's, before the return
                                                           (at the mix's 8 bits a quiet return was cut to nothing) */
        p = mul14(yl[i], gs); c = mul14(yr[i], gs);    /* (>> 16 - SP_IN; both past 2^17: out of line) */
        ol[i] = clampi(p, -98304, 98304); orr[i] = clampi(c, -98304, 98304);   /* (three times full at most: the mix's
                                                           media takes it unheld) */
    }
    if (!any && !loud) sps.quiet = (uint16_t)(sps.quiet + RV_ST > RV_SLEEP ? RV_SLEEP : sps.quiet + RV_ST);
    else sps.quiet = 0;
}
#undef TKM
#undef TKQ
/* the Space silent: its lines, its state (its type and share kept); REVERSE's line (mu-law's silence) or SHIMMER's
 * window too when one comes in */
DMK_SMALL static void sp_clear(void)
{
    uint8_t cur = sps.cur, *z = (uint8_t *)&sps;
    int32_t g = sps.g;
    uint32_t i;
    for (i = 0; i < SP_MEM; i++) sp_mem[i] = 0;
    for (i = 0; i < sizeof sps; i++) z[i] = 0;
    sps.cur = cur; sps.g = g;
    if (cur == SP_REVERSE) for (i = 0; i < SR_LEN; i++) sr.b[i] = 0xFF;
    if (cur == SP_SHIMMER) for (i = 0; i < SH_LEN; i++) sr.h[i] = 0;
}
static int sp_busy(void) { return sps.cur || gp.stype; }
/* this run's sends into the queue, a block a row (the second core's, after the chains): each synth's way in from its
 * chain (vbuf, as the mix takes it, the chain's level back up; sp_gb set before), two samples into each step, the
 * send glided across the block */
static int32_t sp_gin[DMK_SYNTHS];                      /* each send where the last block ended */
static void sp_feed(int nb)
{
    int b, i, s;
    for (b = 0; b < nb && spq_i1 - spq_i0 < SP_Q; b++) {
        int32_t *x = spq_in[spq_i1++ & (SP_Q - 1u)];
        for (i = 0; i < RV_ST; i++) x[i] = 0;
        for (s = 0; s < DMK_SYNTHS; s++) {
            const int32_t *sl = &vbuf[0][s][b * DMK_SUB], *sr = &vbuf[1][s][b * DMK_SUB];
            int32_t gi0 = sp_gin[s], gi1 = sp_gb[s][b];
            sp_gin[s] = gi1;
            if (!(gi0 | gi1)) continue;
            for (i = 0; i < RV_ST; i++) {
                int32_t mm = clampi((sl[2 * i] + sr[2 * i] + sl[2 * i + 1] + sr[2 * i + 1]) >> 1, -65535, 65535);
                x[i] += (mm * (gi0 + (((gi1 - gi0) * (i + 1)) >> 3))) >> 15;
            }
        }
    }
}
/* up to n queued blocks through the Space, out queued: a type changed fades out (5.8 ms), the new one comes in from
 * silence; asleep (its tail at a few samples, nothing sent) until something is sent */
static void sp_work(uint32_t n)
{
    int i, want = gp.stype < SP_N ? gp.stype : SP_OFF;
    while (n-- && spq_i0 != spq_i1) {
        const int32_t *x = spq_in[spq_i0++ & (SP_Q - 1u)];
        int32_t g0, g1, *ol = spq_out[spq_o1 & (SP_Q - 1u)][0], *orr = spq_out[spq_o1 & (SP_Q - 1u)][1], any = 0;
        int t;
        spq_o1++;
        if (want != sps.cur && !sps.cur) { sps.cur = (uint8_t)want; sps.g = 0; sp_clear(); }
        if (want == sps.cur) sp_gcur = gp.sgain;
        g0 = sps.g; g1 = clampi(g0 + (want != sps.cur ? -XG_STEP : XG_STEP), 0, 32768);
        sps.g = g1;
        t = sps.cur;
        for (i = 0; i < RV_ST; i++) { ol[i] = orr[i] = 0; any |= x[i]; }
        if (t && sps.quiet >= RV_SLEEP) { if (any) sps.quiet = 0; else t = SP_OFF; }   /* asleep: woken by a send */
        if (t) sp_block(t, x, ol, orr, g0, g1);
        if (want != sps.cur && !g1) { sps.cur = (uint8_t)want; if (want) sp_clear(); }
    }
}
/* the queues from rest: nothing in, a run's reserve of silence out */
DMK_SMALL static void sp_rest(void)
{
    uint32_t i;
    for (i = 0; i < SP_Q * 2u * RV_ST; i++) (&spq_out[0][0][0])[i] = 0;
    spq_i0 = spq_i1 = spq_o0 = 0; spq_o1 = VB_MAX / DMK_SUB;
    for (i = 0; i < DMK_SYNTHS; i++) sp_gin[i] = 0;
}
/* the mix phase's job on the second core: the Space's blocks of a run ago still queued, this run's sends in; the first
 * synth's reverb (rv_out1: the first core runs the second's into rv_out meanwhile) */
static int32_t rv_out1[2][VB_MAX / 2] POOL;
static void sp_job(void)
{
    int i;
    if (sp_live) { sp_work(SP_Q); sp_feed(sp_nb); }
    if (rv_busy(0)) {
        for (i = 0; i < rv_nb * RV_ST; i++) rv_out1[0][i] = rv_out1[1][i] = 0;
        rv_run(0, rv_out1[0], rv_out1[1]);
    }
}
