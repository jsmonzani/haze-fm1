/* MEDIA: TAPE (wow drifting in rate, flutter, head loss, saturation), CASSETTE (a faster warble, the top closing as
 * it gets loud, dropouts), VHS (band-limited, a slow deep wobble with a wandering time base, and now and then the
 * tracking slipping: in over 150 ms and out over 400, the pitch bending down and back, the sound dimming and ducking
 * under a soft hiss; nothing sudden) */
static void media_block(int sy, const synth_t *p, int32_t *x, int t)   /* (sy: the state's slot; p: its settings) */
{
    int i, k0 = p->mk[0], k1 = p->mk[1], k2 = p->mk[2], k3 = p->mk[3];
    int32_t tone = T_OP[64 + k1 / 2];
    fx[sy].wd += ((int32_t)(xs32(&fx[sy].mrng) >> 22) - 512 - fx[sy].wd) >> 6;   /* the wow's rate wanders */
    if (t == FM_CASS && !fx[sy].drop && (xs32(&fx[sy].mrng) >> 20) < (uint32_t)k3 / 10u)  /* a dropout begins */
        { fx[sy].drop = 450 + (int32_t)(fx[sy].mrng % 5000u); fx[sy].drop_g = 16000 + (int32_t)(fx[sy].mrng % 12000u); }
    if (t == FM_VHS && !fx[sy].track && !fx[sy].tenv && (xs32(&fx[sy].mrng) >> 16) < (uint32_t)(k3 * k3) >> 11)
        fx[sy].track = 13000 + (int32_t)(fx[sy].mrng % 60000u);   /* the tracking slips (~3 s apart at full): 0.3-1.7 s */
    for (i = 0; i < DMK_SUB; i++) {
        int32_t m, d, pos, f, y, a, c;
        uint32_t j, rate = t == FM_TAPE ? p->twow : t == FM_CASS ? p->twow + (uint32_t)k2 * 1200u : p->twow / 2u + (uint32_t)k2 * 1000u;
        METER(dmeter.sat_line += x[i] > 32767 || x[i] < -32768);
        tp_buf[sy][fx[sy].tw & (TP_LEN - 1)] = (int16_t)sat16(x[i]);
        fx[sy].wow += rate + (uint32_t)(fx[sy].wd * 30);
        fx[sy].flut += p->tflut;
        m = (sinp(fx[sy].wow) * 48 + sinp(fx[sy].flut)) >> 6;
        if (t == FM_VHS) {                              /* the jitter: the time base wandering, not a new place each sample */
            fx[sy].jit += ((int32_t)(xs32(&fx[sy].mrng) >> 20) - 2048 - fx[sy].jit) >> 6;
            m += fx[sy].jit / 8;
        }
        d = (t == FM_CASS ? 300 : 400) * 256 + mulc(m, t == FM_TAPE ? p->tdepth : 100 + k0 * (t == FM_VHS ? 300 : 220), 15);   /* (m under
                                                           25100: the depth to 101600) */
        /* tracking: the pitch dips, glided (a jump in the line's read would click) */
        if (fx[sy].track || fx[sy].tenv) {              /* tracking: its envelope, in over 150 ms, out over 400 */
            if (fx[sy].track) { fx[sy].track--; fx[sy].tenv += fx[sy].tenv < 32763 ? 5 : 32768 - fx[sy].tenv; }
            else fx[sy].tenv -= fx[sy].tenv > 2 ? 2 : fx[sy].tenv;
            d += (fx[sy].tenv * (k3 + 30)) >> 8;        /* read later by up to 80 samples: the pitch bends, gently */
        }
        pos = (int32_t)((fx[sy].tw << 8) - (uint32_t)d);   /* (unsigned: it wraps, no overflow, ~6 minutes on) */
        j = (uint32_t)(pos >> 8); f = pos & 255;
        y = (tp_buf[sy][j & (TP_LEN - 1)] * (256 - f) + tp_buf[sy][(j + 1) & (TP_LEN - 1)] * f) >> 8;
        fx[sy].tw++;
        if (t == FM_TAPE) {
            fx[sy].hl = op_step(fx[sy].hl, y, p->thl);
            y = curve(T_LIM, (fx[sy].hl * p->tdrive) >> 8);   /* clean until AMOUNT drives it */
            y = (y * p->tcomp) >> 15;                   /* its gain taken back: AMOUNT bends, not louder (it was 5 dB) */
        } else if (t == FM_CASS) {
            a = y < 0 ? -y : y;
            fx[sy].fol += (a - fx[sy].fol) >> 8;
            c = tone - (fx[sy].fol >> 3);               /* loud: the top closes */
            if (fx[sy].drop) fx[sy].drop--;             /* a dropout: in and out over 3 ms, as the tape lifts */
            fx[sy].dd += ((fx[sy].drop ? 32768 : 0) - fx[sy].dd) >> 7;
            c -= (3000 * fx[sy].dd) >> 15;
            y = (y * (32768 - (((32768 - fx[sy].drop_g) * fx[sy].dd) >> 15))) >> 15;
            if (c < 1500) c = 1500;
            fx[sy].lp1 = op_step(fx[sy].lp1, y, c);
            fx[sy].lp2 = op_step(fx[sy].lp2, fx[sy].lp1, c);
            y = curve(T_LIM, fx[sy].lp2 * 5 / 4);
        } else {
            fx[sy].hp = op_sh(fx[sy].hp, y * 256, 9);    /* ~80 Hz out */
            y -= fx[sy].hp >> 8;
            c = fx[sy].tenv ? tone - ((tone * (fx[sy].tenv >> 1)) >> 15) : tone;   /* tracking dims the top */
            fx[sy].lp1 = op_step(fx[sy].lp1, y, c);
            fx[sy].lp2 = op_step(fx[sy].lp2, fx[sy].lp1, c);
            y = fx[sy].lp2;
            if (fx[sy].tenv) {                          /* and ducks it a little under a soft hiss that rides the sound */
                a = y < 0 ? -y : y;
                if (a > fx[sy].fol) fx[sy].fol += (a - fx[sy].fol) >> 4; else fx[sy].fol -= (fx[sy].fol >> 13) + (fx[sy].fol > 0);
                c = fx[sy].fol > 2048 ? 32768 : fx[sy].fol * 16;
                fx[sy].nb += ((((int32_t)xs32(&fx[sy].mrng) >> 19) * k3 >> 7) - fx[sy].nb) >> 3;
                //JSM y = ((y * (32768 - fx[sy].tenv / 4)) >> 15) + ((((fx[sy].nb * c) >> 15) * (fx[sy].tenv >> 1)) >> 15);
                y = (y * (32768 - fx[sy].tenv / 4)) >> 15;
            }
            y = curve(T_LIM, y);
        }
        x[i] = y;
    }
}
/* MEDIA's later three: VINYL (a record at 33 1/3: the platter's slow wow, a little warp, the top rolled off; its
 * surface's crackle, most of it small, and a rumble under it), RADIO (AM through a small speaker: a 150 Hz - 5 kHz band
 * BAND narrows to 600 Hz - 1.2 kHz and TONE moves, its top four poles; static in the band; the station drifting off and back, the static
 * rising as it fades), DICTAPHONE (a microcassette: narrow, a fast capstan warble on a slower wow, the automatic level
 * squeezing it, its hiss and motor raised in the gaps; SPEED: the slower, the darker and the more it warbles). Their
 * noise rides the sound and its tail (~3 s, the needle still on the record), so a quiet synth is quiet */
static void media_new(int sy, const synth_t *p, int32_t *x, int t)   /* (sy: the state's slot; p: its settings) */
{
    int i, k0 = p->mk[0], k1 = p->mk[1], k2 = p->mk[2], k3 = p->mk[3];
    int32_t g0 = fx[sy].ng, g1, pk = 0, gs;
    for (i = 0; i < DMK_SUB; i++) { int32_t a = x[i] < 0 ? -x[i] : x[i]; if (a > pk) pk = a; }
    pk <<= 8;
    if (pk > fx[sy].nfl) fx[sy].nfl += (pk - fx[sy].nfl) >> 2;
    else fx[sy].nfl -= (fx[sy].nfl >> 12) + (fx[sy].nfl > 0);   /* ~1.5 s a block at a time */
    g1 = fx[sy].nfl > (2048 << 8) ? 32768 : fx[sy].nfl >> 4;
    fx[sy].ng = g1;
    gs = (g1 - g0) / DMK_SUB;
    if (t == FM_VINYL) {
        int32_t depth = k0 * 280, tone = T_OP[64 + k1 / 2]; // JSM , rum = k3;
        uint32_t crk = (uint32_t)(k2 * k2) / 17u;       /* crackles a sample, in 2^-20: ~40 a second at full */
        int32_t m, d = fx[sy].md, ds;
        fx[sy].vph += 54045u * DMK_SUB;                 /* a turn each 1.8 s */
        m = sinp(fx[sy].vph) + sinp(fx[sy].vph * 2u) / 5;   /* off its centre, a little warped: up to ~1.1 % */
        fx[sy].md = 200 * 256 + ((m * depth) >> 15);
        ds = (fx[sy].md - d) / DMK_SUB;
        for (i = 0; i < DMK_SUB; i++) {
            int32_t pos, f, y, n, g = g0 + gs * i;
            uint32_t j, r;
            tp_buf[sy][fx[sy].tw & (TP_LEN - 1)] = (int16_t)sat16(x[i] / 2);   /* (the line at half level, as the tapes keep it) */
            pos = (int32_t)((fx[sy].tw << 8) - (uint32_t)(d += ds));
            j = (uint32_t)(pos >> 8); f = pos & 255;
            y = ((tp_buf[sy][j & (TP_LEN - 1)] * (256 - f) + tp_buf[sy][(j + 1) & (TP_LEN - 1)] * f) >> 8) * 2;
            fx[sy].tw++;
            fx[sy].vlp[0] = op_step(fx[sy].vlp[0], y, tone);
            fx[sy].vlp[1] = op_step(fx[sy].vlp[1], fx[sy].vlp[0], tone);
            r = xs32(&fx[sy].mrng);
            n = ((int32_t)r >> 20) * k2 >> 10;          /* the surface's hiss, faint */
            if ((r >> 12) < crk) {                      /* a crackle: its size cubed, so most are small */
                uint32_t q = xs32(&fx[sy].mrng), a = q >> 17;
                a = (((a * a) >> 15) * a) >> 15;
                fx[sy].mcrk = (int32_t)((a * (uint32_t)(24 + k2)) >> 9) * (q & 1u ? -1 : 1);
            }
            n += fx[sy].mcrk; fx[sy].mcrk = fx[sy].mcrk * 5 / 8;
            fx[sy].vrm[0] += mulc(187, (((int32_t)r >> 16) * 256) - fx[sy].vrm[0], 15);   /* ~40 Hz */
            fx[sy].vrm[1] += mulc(187, fx[sy].vrm[0] - fx[sy].vrm[1], 15);
            // JSM n += ((fx[sy].vrm[1] >> 8) * rum) >> 9;     /* the rumble, ~-43 dB at full */
            x[i] = curve(T_LIM, fx[sy].vlp[1] + ((n * g) >> 15));
        }
    } else if (t == FM_RADIO) {
        int sh = (k1 - 64) * 13 / 64, lo = clampi(37 + k0 * 25 / 127 + sh, 0, 127), hi;
        int32_t fade, lvl, /*sa,*/ chp, c, mk = 280 + k0 * 4;   /* (1.1x, to 3.1x as BAND narrows) */
        if (--fx[sy].rcnt <= 0) {                       /* the drift: somewhere new each 0.1 - 0.85 s, most often near */
            uint32_t q = xs32(&fx[sy].mrng);
            fx[sy].rcnt = 300 + (int32_t)(q >> 21);
            q = xs32(&fx[sy].mrng) >> 17;
            fx[sy].rdt = (int32_t)((q * q) >> 15);
        }
        fx[sy].rdr += (fx[sy].rdt - fx[sy].rdr) >> 9;  /* glided, ~0.9 Hz */
        fade = (fx[sy].rdr * k3) >> 7;
        lvl = 32768 - ((fade * 5) >> 3);                /* down to ~-8.5 dB as it drifts (to -12: 5 dB under at full) */
        //sa = k2 * (64 + (fade >> 8));                   /* the static, up as the station goes */
        hi = clampi(101 - k0 * 22 / 127 + sh - (fade * 10 >> 15), 0, 127);
        chp = T_OP[lo]; c = T_OP[hi];
        for (i = 0; i < DMK_SUB; i++) {
            int32_t y, n, g = g0 + gs * i;
            uint32_t r = xs32(&fx[sy].mrng);
            tp_buf[sy][fx[sy].tw++ & (TP_LEN - 1)] = (int16_t)sat16(x[i] / 2);   /* (the line kept, for a type after, at half level) */
            // JSM n = ((int32_t)r >> 18) * sa >> 15;          /* hiss and, now and then, a crackle in it */
            if ((r >> 12) < (uint32_t)k2 * 3u) fx[sy].mcrk = ((int32_t)xs32(&fx[sy].mrng) >> 19) * k2 >> 7;
            n /*+*/= fx[sy].mcrk; fx[sy].mcrk = fx[sy].mcrk * 3 / 4;
            y = clampi(mulc(lvl, x[i], 15) + ((n * g) >> 15), -49151, 49151);   /* (lvl 2^15 at most) */
            fx[sy].rhp[0] = op_step(fx[sy].rhp[0], y, chp); y -= fx[sy].rhp[0];
            fx[sy].rhp[1] = op_step(fx[sy].rhp[1], y, chp); y -= fx[sy].rhp[1];
            fx[sy].rlp[0] = op_step(fx[sy].rlp[0], y, c);   /* the top: four poles, as a receiver's is steep */
            fx[sy].rlp[1] = op_step(fx[sy].rlp[1], fx[sy].rlp[0], c);
            fx[sy].rlp[2] = op_step(fx[sy].rlp[2], fx[sy].rlp[1], c);
            fx[sy].rlp[3] = op_step(fx[sy].rlp[3], fx[sy].rlp[2], c);
            x[i] = curve(T_SAT, (fx[sy].rlp[3] * mk) >> 8);   /* the small speaker: made up, and soft at the top */
        }
    } else {                                            /* DICTAPHONE */
        int32_t mul = 256 + (127 - k2) * 2, af = (k0 * 9 * mul) >> 8, aw = (k0 * 46 * mul) >> 8;
        int32_t c = T_OP[clampi(84 + k2 * 14 / 127 + (k1 - 64) * 13 / 64, 0, 127)], chp = T_OP[50];
        int32_t hiss = 64 + (127 - k2), gmax = 256 + k3 * 14, a0 = fx[sy].agc_g, a1, as, pk2 = 0, fl, d = fx[sy].md, ds;
        uint32_t fr = 680000u + (uint32_t)k2 * 3800u; //, mi;   /* the capstan: 7 .. 12 Hz */
        /* the level control: from what it heard (in fast, out over ~0.2 s), the gain toward 6000, at most SQUASH's
         * (8x), glided; a block's step across it */
        a1 = fx[sy].agc * gmax > (5400 << 8) ? (5400 << 8) / (fx[sy].agc + 1) : gmax;   /* (3800: 4 dB under at full) */
        a1 = 256 + (((a1 - 256) * k3) >> 7);
        fx[sy].agc_g += (a1 - fx[sy].agc_g) >> 3;
        as = (fx[sy].agc_g - a0) / DMK_SUB;
        fx[sy].fph += fr * DMK_SUB;
        fx[sy].wow += (146000u + (uint32_t)(fx[sy].wd * 20)) * DMK_SUB;   /* ~1.5 Hz, its rate wandering */
        fl = sinp(fx[sy].fph);
        fx[sy].md = 150 * 256 + ((fl * af + sinp(fx[sy].wow) * aw) >> 15);
        ds = (fx[sy].md - d) / DMK_SUB;
        //mi = 97000000u + (uint32_t)k2 * 200000u + (uint32_t)(fl * 40);   /* the motor's whine, ~1 kHz, warbling */
        for (i = 0; i < DMK_SUB; i++) {
            int32_t pos, f, y, n, g = g0 + gs * i, a;
            uint32_t j, r = xs32(&fx[sy].mrng);
            tp_buf[sy][fx[sy].tw & (TP_LEN - 1)] = (int16_t)sat16(x[i] / 2);
            pos = (int32_t)((fx[sy].tw << 8) - (uint32_t)(d += ds));
            j = (uint32_t)(pos >> 8); f = pos & 255;
            y = ((tp_buf[sy][j & (TP_LEN - 1)] * (256 - f) + tp_buf[sy][(j + 1) & (TP_LEN - 1)] * f) >> 8) * 2;
            fx[sy].tw++;
            //fx[sy].mph += mi;
            //n = ((((int32_t)r >> 22) * hiss) >> 9) + (sinp(fx[sy].mph) >> 10);
            n = (((int32_t)r >> 22) * hiss) >> 9; // JSM remove motor noise
            y += (n * g) >> 15;                         /* under the level control: it raises them in the gaps */
            fx[sy].rhp[0] = op_step(fx[sy].rhp[0], y, chp); y -= fx[sy].rhp[0];   /* ~300 Hz up */
            fx[sy].rlp[0] = op_step(fx[sy].rlp[0], y, c);
            fx[sy].rlp[1] = op_step(fx[sy].rlp[1], fx[sy].rlp[0], c);
            y = fx[sy].rlp[1] * 5 / 4;                  /* (the band made up) */
            a = y < 0 ? -y : y;
            if (a > pk2) pk2 = a;
            x[i] = curve(T_LIM, mulc(a0 + as * (i + 1), y, 8));   /* (its gain 2034 at most, Q8) */
        }
        if (pk2 > fx[sy].agc) fx[sy].agc += (pk2 - fx[sy].agc) >> 1;
        else fx[sy].agc -= (fx[sy].agc >> 9) + (fx[sy].agc > 0);
        fx[sy].wd += ((int32_t)(xs32(&fx[sy].mrng) >> 22) - 512 - fx[sy].wd) >> 6;
    }
}
