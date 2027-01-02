/* ---- each synth's effects, after its voices: COLOUR, MEDIA, MOTION (docs/plan.md, 1.2); knobs 0..127 */
static inline uint32_t xs32(uint32_t *r) { uint32_t x = *r; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *r = x; }

#define TP_LEN 2048u                                    /* MEDIA's line: 46 ms, read back by wow and flutter */
#define CH_LEN 1024u                                    /* MOTION's line: the chorus's 23 ms */
static int16_t tp_buf[2][TP_LEN] POOL;                  /* (since 0.5 one MEDIA, on the mix: its left, its right) */
static int16_t ch_buf[DMK_SYNTHS][CH_LEN] POOL;
static struct {
    uint32_t tw, wow, flut, rng, wdrift, warb, tick, cw, clfo, hold_ph, vib;
    int32_t hl, lp1, lp2, hp, fol, drop, drop_g, track, track_g, wd, dd, toff, tenv, jit, nb;   /* MEDIA */
    int32_t clp, hold, sl, band[2], peak[3], step[3], frame, crk, nfol, nlp, sdc, lg[3];   /* COLOUR */
    uint32_t hum;                                       /* (its phase: it wraps) */
    int32_t chlp[2];                                    /* MOTION */
    int32_t wlo, wpre, wtl, wdc, dpre, dg, dfi, dfo;    /* WARM; DISTORT, its level's gain (Q8) and what it hears */
    uint32_t mrng;                                      /* MEDIA's dice (its own: the mix's two sides throw the same) */
    int32_t ng, nfl, mcrk, md;                          /* a medium's own noise: its gain, the follower it rides (Q8), a crackle;
                                                           the later media's delay (Q8), as the block began */
    int32_t vlp[2], vrm[2];                             /* VINYL: the top rolled off, the rumble */
    uint32_t vph, mph, fph;                             /* the platter; the dictaphone's motor, its capstan */
    int32_t rhp[2], rlp[4], rdr, rdt, rcnt;             /* RADIO: the band; the drift, where it goes, when it turns */
    int32_t agc, agc_g;                                 /* DICTAPHONE: the level it hears, its gain (Q8) */
    int32_t px[2][4], py[2][4], pfb[2];                 /* PHASER: each side's stages, the fed back */
    int32_t fdc[2], ftl[2];                             /* FLANGER: the DC of each side's copy, its tone */
    uint32_t eph[2];                                    /* ENSEMBLE: the slow sweep, the fast */
    int32_t ed[3];                                      /*   each tap's delay (Q8), as the block began */
    uint32_t tph, tstep;                                /* TREMOLO: its place, its step a block (dmk_seq: the tempo's) */
    int32_t tg[2];                                      /*   each side's gain, as the block began */
    int32_t xg[3];                                      /* each row's share while its type changes, Q15 */
    uint8_t gate, cur[3];                               /* the holes; the type each row runs now */
} fx[DMK_SYNTHS];

/* COLOUR (since 0.4.17 the whole mix's, the owner's: a side in each slot, gcol's settings): SATURATE (drive into the
 * tape's curve, a bias for even harmonics, a tone after), CRUSH (bits, a rate held by a jittered clock, a low-pass
 * before), LOSSY (three bands, each quantized by its last frame's peak, the weak and random ones dropped: a codec's
 * smear and holes), NOISE (hiss, crackle and hum riding the sound) */
static void colour_block(int sy, const synth_t *p, int32_t *x, int type)   /* (sy: the state's slot; p: its settings) */
{
    int i, k0 = p->ck[0], k1 = p->ck[1], k2 = p->ck[2], k3 = p->ck[3];
    int32_t tone = T_OP[64 + k1 / 2];
    if (type == FC_SAT) {
        int32_t drive = 256 + k0 * 14, bias = k2 * 60, base = curve(T_SAT, bias), mix = k3 * 258;   /* (the bias after
                                                           the drive: driven, it took the curve to its flat top, 14 dB
                                                           down at both full) */
        for (i = 0; i < DMK_SUB; i++) {
            int32_t y = curve(T_SAT, ((x[i] * drive) >> 8) + bias) - base;
            y = y * 256 / (160 + drive / 3 + (drive - 256) * 2 / 7);   /* about the level it went in at (0.4.11: driven
                                                           hard it was 4 dB over) */
            fx[sy].sdc = op_sh(fx[sy].sdc, y * 256, 10); /* the bias's DC, out (~7 Hz, Q8) */
            y -= fx[sy].sdc >> 8;
            fx[sy].clp = op_step(fx[sy].clp, y, tone);
            x[i] += ((fx[sy].clp - x[i]) * mix) >> 15;
        }
    } else if (type == FC_CRUSH) {
        int sh = k0 * 10 / 127, k = 127 - k2;           /* (to 6 bits: past them a mix's quiet parts were all gone, 16
                                                           dB down) */
        uint32_t step = 1800u + (uint32_t)(k * k) * 4u; /* (held at 1.2 kHz at the most: lower, 12 dB down) */
        int32_t post = step * 2u > 32767u ? 32767 : (int32_t)(step * 2u);   /* ~0.6 of the held rate */
        for (i = 0; i < DMK_SUB; i++) {
            fx[sy].clp = op_step(fx[sy].clp, x[i], tone);
            fx[sy].hold_ph += step + (k3 ? (xs32(&fx[sy].rng) >> 20) * (uint32_t)k3 / 8u : 0u);
            if (fx[sy].hold_ph >= 65536u) {
                fx[sy].hold_ph &= 65535u;
                fx[sy].hold = sh ? ((fx[sy].clp + (1 << (sh - 1))) >> sh) * (1 << sh) : fx[sy].clp;   /* (a negative
                                                           value shifted left is undefined: times) */
            }
            fx[sy].sl = op_step(fx[sy].sl, fx[sy].hold, post);   /* the stairs' edges: no clicks of their own */
            x[i] = fx[sy].sl;
        }
    } else if (type == FC_LOSSY) {
        int frame = 64 << (k2 * 3 / 128), bits[3];
        bits[0] = 9 - k0 * 5 / 127; bits[1] = 8 - k0 * 5 / 127; bits[2] = 7 - k0 * 5 / 127;   /* the top never a sign alone */
        for (i = 0; i < DMK_SUB; i++) {
            int32_t b[3], y = 0;
            int j;
            fx[sy].band[0] = op_step(fx[sy].band[0], x[i], 2300);    /* ~500 Hz */
            fx[sy].band[1] = op_step(fx[sy].band[1], x[i], 13000);   /* ~3 kHz */
            b[0] = fx[sy].band[0]; b[1] = fx[sy].band[1] - fx[sy].band[0]; b[2] = x[i] - fx[sy].band[1];
            for (j = 0; j < 3; j++) {
                int32_t a = b[j] < 0 ? -b[j] : b[j], st = fx[sy].step[j];
                if (a > fx[sy].peak[j]) fx[sy].peak[j] = a;
                /* a hole: this band dropped this frame, faded out and back in 1.5 ms (a cut would click) */
                a = st > 1 ? (b[j] + (b[j] < 0 ? -st / 2 : st / 2)) / st * st : b[j];
                if (fx[sy].lg[j] == 32768 && !(fx[sy].gate >> j & 1u)) { y += a; continue; }
                if (fx[sy].gate >> j & 1u) { if (fx[sy].lg[j] > 0) fx[sy].lg[j] -= 512; }
                else fx[sy].lg[j] += 512;
                y += (a * (fx[sy].lg[j] >> 1)) >> 14;
            }
            fx[sy].clp = op_step(fx[sy].clp, y, tone);
            x[i] = fx[sy].clp;
            if (++fx[sy].frame >= frame) {              /* a frame: the steps from its peaks; the holes drawn */
                int32_t top = 1;
                fx[sy].frame = 0;
                for (j = 0; j < 3; j++) if (fx[sy].peak[j] > top) top = fx[sy].peak[j];
                fx[sy].gate = 0;
                for (j = 0; j < 3; j++) {
                    fx[sy].step[j] = fx[sy].peak[j] >> bits[j];
                    if (j && k3 && (fx[sy].peak[j] < top / 12 || (int32_t)(xs32(&fx[sy].rng) >> 25) < k3 / (4 - j)))
                        fx[sy].gate |= (uint8_t)(1u << j);
                    fx[sy].peak[j] = 0;
                }
            }
        }
    } else if (type == FC_NOISE) {
        for (i = 0; i < DMK_SUB; i++) {
            int32_t a = x[i] < 0 ? -x[i] : x[i], g, n;
            if (a > fx[sy].nfol) fx[sy].nfol += (a - fx[sy].nfol) >> 4;   /* rides the sound, its tail too */
            else fx[sy].nfol -= (fx[sy].nfol >> 14) + (fx[sy].nfol > 0);   /* at least a step: it reaches zero */
            g = fx[sy].nfol > 4096 ? 32768 : fx[sy].nfol * 8;
            fx[sy].nlp += ((((int32_t)xs32(&fx[sy].rng) >> 16) - fx[sy].nlp) * tone) >> 15;
            n = fx[sy].nlp * k0 / 5200;                 /* the hiss: at most ~-26 dB of the sound's full scale */
            if ((xs32(&fx[sy].rng) >> 12) < (uint32_t)(k2 * k2 * k2) >> 10) {   /* a crackle: a pop of either sign */
                uint32_t r = xs32(&fx[sy].rng);
                fx[sy].crk = (int32_t)(300u + (r & 0x3FFu)) * (r >> 31 ? -1 : 1);
            }
            n += fx[sy].crk; fx[sy].crk = fx[sy].crk * 5 / 8;
            fx[sy].hum += 4870390;                      /* 50 Hz */
            // JSM n += ((sinp((uint32_t)fx[sy].hum) + sinp((uint32_t)fx[sy].hum * 3u) / 3) * k3) >> 13;
            x[i] += (n * g) >> 15;
        }
    } else if (type == FC_WARM) {                       /* a triode's lean: the lows and mids bent (an even harmonic, a
                                                           soft top), the highs passed by clean so it thickens without
                                                           fizz; BODY lifts the lows into it, TILT turns the result */
        int32_t drive = 256 + k0 * 6, even = k0 * 64, body = k2 * 2, tilt = (k1 - 64) * 256, mix = k3 * 258;
        int32_t comp = 65536 / drive, lin = (65536 + k0 * 100) / (256 + body / 2);   /* as loud as it came in (+1.5 dB at
                                                           full), small; BODY paid back */
        for (i = 0; i < DMK_SUB; i++) {
            int32_t v, u, q, y;
            fx[sy].wlo = op_step(fx[sy].wlo, x[i], 750);          /* ~170 Hz: the body */
            v = x[i] + ((fx[sy].wlo * body) >> 8);
            fx[sy].wpre = op_step(fx[sy].wpre, v, 14000);         /* ~4 kHz: below it bends, above it is clean */
            u = clampi((fx[sy].wpre * drive) >> 8, -65535, 65535);
            q = ((u >> 1) * (u >> 1)) >> 15;                          /* u^2 / 2^17 */
            y = curve(T_SAT, u - ((q * even) >> 13));                 /* up to 0.25 u^2: the bottom bent harder */
            fx[sy].wdc = op_sh(fx[sy].wdc, y * 256, 10);               /* its DC out (~7 Hz, Q8) */
            y -= fx[sy].wdc >> 8;
            y = ((((y * comp) >> 8) + v - fx[sy].wpre) * lin) >> 8;
            fx[sy].wtl = op_step(fx[sy].wtl, y, 3500);            /* ~800 Hz: the tilt's hinge */
            y += mulc(tilt, 2 * fx[sy].wtl - y, 15);    /* (tilt and mix under 2^15) */
            x[i] += mulc(mix, y - x[i], 15);
        }
    } else if (type == FC_DIST) {                       /* drive into a clip whose knee is soft; SHAPE turns it into a
                                                           fold (a sine of the drive: past full it folds back) */
        int32_t drive = 256 + k0 * k0 / 2, fold = k2 * 258, mix = k3 * 258, g0 = fx[sy].dg, g1, sin_ = 0, sout = 0, gst;
        /* the level matched, slowly (~0.2 s): what went in against what the clip made of it, +3.5 dB (its tone and mix take some back), at most as it
         * made it (a drive loudens the quiet sounds most, and a fixed law can't know the sound) */
        g1 = fx[sy].dfo > 64 ? fx[sy].dfi * 384 / fx[sy].dfo : g0;   /* (a mean level: 32 bits hold it x 384) */
        g1 = clampi(g1, 8, 256);
        g1 = g0 + ((g1 - g0) >> 3);
        fx[sy].dg = g1;
        gst = (g1 - g0) / DMK_SUB;
        for (i = 0; i < DMK_SUB; i++) {
            int32_t u, c, y;
            fx[sy].dpre = op_step(fx[sy].dpre, x[i], 18000);      /* ~5 kHz in: fewer of the fold's aliases */
            u = mulc(drive, fx[sy].dpre, 8);              /* (drive under 8400) */
            c = curve(T_LIM, u);
            y = c + (((sinp((uint32_t)u << 15) - c) * fold) >> 15);
            sin_ += (x[i] < 0 ? -x[i] : x[i]) >> 4; sout += (y < 0 ? -y : y) >> 4;
            y = (y * (g0 + gst * (i + 1))) >> 8;
            fx[sy].clp = op_step(fx[sy].clp, y, tone);
            x[i] += mulc(mix, fx[sy].clp - x[i], 15);
        }
        fx[sy].dfi += (sin_ - fx[sy].dfi) >> 9;         /* a block's mean, in and out (~0.2 s) */
        fx[sy].dfo += (sout - fx[sy].dfo) >> 9;
    }
}
