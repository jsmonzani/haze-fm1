/* ---- a synth's sound, in the units the voices use; sp_sync (dmk_ui.c) sets it from the controls */
enum { FT_LP24, FT_LP12, FT_HP, FT_BP, FT_NOTCH, FT_PEAK, FT_VOWEL, FT_OFF };
/* each row's types; the later ones after, so a stored type keeps its place (dmk_store's version 6) */
enum { FC_OFF, FC_SAT, FC_CRUSH, FC_LOSSY, FC_NOISE, FC_WARM, FC_DIST };                  /* COLOUR */
#define FC_HEAVY FC_LOSSY                               /* the costliest colour (the load test's, --cpu's): measured */
enum { FM_OFF, FM_TAPE, FM_CASS, FM_VHS, FM_VINYL, FM_RADIO, FM_DICTA };                  /* MEDIA */
enum { FO_OFF, FO_CHORUS, FO_VIB, FO_DRIFT, FO_ENS, FO_PHASER, FO_FLANGER, FO_TREM };      /* MOTION */
enum { RV_OFF, RV_ROOM, RV_PLATE, RV_SPRING, RV_HALL, RV_N };   /* each synth's REVERB (FX's first row, since 0.4.17) */
#define RV_HEAVY RV_PLATE                               /* the costliest (the load test's, --cpu's): measured */
enum { DT_OFF, DT_DELAY, DT_PING, DT_TAPE, DT_GRAINS, DT_N };   /* each synth's DELAY (the shared echo's two since 0.4.18) */
#define DT_HEAVY DT_GRAINS                              /* (measured: 86 a synth, the plain delay 53) */
enum { SP_OFF, SP_HALL, SP_SPACE, SP_HAZE, SP_BLOOM, SP_LOFI, SP_SHIMMER, SP_REVERSE, SP_FREEZE, SP_N };   /* the SPACE's */
#define SP_HEAVY SP_REVERSE                             /* (measured: 287 a sample, the hall 244) */


#define LTUNE_NOISE 127
#define LTUNE_SQUARE 126


enum { LSRC_SAMPLE = 0, LSRC_NOISE = 1, LSRC_SQUARE = 2 };
// square vibrato
#define SQ_LFO_INC   876484u/2u   /* 9hZ / 2 = 4.5hZ (9ULL << 32) / 44100 @ 44.1 kHz */
#define SQ_LFO_DEPTH_Q15 420      /* 420 = ~±1.2% (~±20 cents); baisse à 160 pour ~±8 cents */
#define SQ_GAIN_Q15 12000         /* 16384 ~-6 dB (32768 = 0 dB, 8192 = -12 dB) */
typedef struct {
    uint8_t smp, loops, ftype, tape;
    int16_t tune, cut, fenv;       /* semitones; the cutoff's index 0..255 (255: open); the envelope's reach in indexes */
    int8_t fine;                   /* cents, -50..50 */
    uint16_t start, resq, dec, rel;   /* blocks; damping Q14; decay and release factors Q16 a block */
    uint16_t la, lb;               /* LOOP Set's blocks: from, to (the Loop row) */
    uint32_t atk;                  /* the attack's step a block, Q24 */
    int32_t sus, level, gl, gr, ssend;   /* Q24; Q15 ... (ssend: to the SPACE) */
    int32_t pan;                   /* 0..127 as turned (the LFO swings it) */
    int32_t width;                 /* its stereo's width, Q8 (256 as it is, 0 one, 508 twice) */
    int32_t tdepth, tdrive, tcomp; /* the tape's wow depth (Q8 samples a unit of the sine), drive Q8, its makeup Q15 */
    uint16_t thl;                  /* its head loss, a one-pole Q15 */
    uint32_t twow, tflut;          /* its wow's and flutter's phase steps */
    uint8_t colour, media, motion; /* the rows' effects (FC_, FM_, FO_), 0 off (colour and media: the whole mix's, gcol's
                                      and gmed's) */
    uint8_t dtype, ddiv;           /* the DELAY (FX row 2, the owner's: one a synth): its type (DT_); its division */
    int32_t dmix, dtone, dfb;      /*   its wet share Q15, its tone (a one-pole), its regen Q15 */
    uint32_t dtime;                /*   (dmk_seq: its time, quarter-rate samples, of the tempo)  */
    uint32_t etime;                /*   the TAPE ECHO's, free: quarter-rate samples */
    int32_t glen, gdens, gtex;     /*   the GRAINS': length (quarter-rate samples), a grain's step a sample (Q16), texture */
    uint8_t rtype, rsize, rx;      /* the REVERB (FX's first row): its type (RV_), SIZE and its type's own knob, 0..127 */
    int32_t ramt, rdamp;           /*   how much goes in, Q15 (its AMOUNT); its tone, a one-pole Q15 */
    uint8_t ck[4], mk[4], ok[4];   /* their knobs, 0..127 as turned */
    /* the LAYER: its recording, loop and tune (semitones), its share of the voice (Q15, 0: off) and tone (a one-pole) */
    uint8_t lsmp, lloops;
    int16_t ltune;
    int32_t lblend, ltone;
    /* VOICE: glide's factor a block (Q16, 0: none), velocity's reach (0..127), the cutoff's tracking of the key
     * (indexes a semitone, Q8), the voices' rate (GRIT: 0 full, 1 half, 2 a quarter); FILTER's drive (Q8, 256 none)
     * and the level it gives back (Q8) */
    uint16_t glide;
    uint8_t vel, grit;
    int16_t track;
    int32_t drive, dcomp;
    /* the LFO: its shape, target, sync (sixteenths a cycle, 0 free) and retrigger; its free step a block, depth (Q15
     * on a straight law; the pitch squares it) and fade (blocks to full) */
    uint8_t lshape, ltarget, lsync, lretrig;
    uint32_t lrate;
    int32_t ldepth;
    uint16_t lfade;
} synth_t;
enum { LT_PITCH, LT_CUTOFF, LT_LEVEL, LT_PAN, LT_START };         /* the LFO's targets */
static synth_t syn[DMK_SYNTHS];

static inline uint8_t synth_layer_mode(const synth_t *p)
{
    if (p->ltune == LTUNE_NOISE) return LSRC_NOISE;
    if (p->ltune == LTUNE_SQUARE) return LSRC_SQUARE;
    return LSRC_SAMPLE;
}

/* the shared SPACE's controls (sp_sync sets them from GLO's Space row) and the mix's width: its return (Q15), its
 * damping (a one-pole, Q15), its tank's two halves' decays (Q15), its sweep's depth (Q8 steps) and rate, FREEZE's
 * share of new sound in (Q15), SHIMMER's octave fed back (Q15), REVERSE's segment (half-rate steps) and its reciprocal
 * (Q24 over it), the type's level (Q8) */
static struct { int32_t sret, sdamp, sga, sgb, smod, sgin, sshine, srlen, srinv, sgain, width; uint32_t srate; uint8_t stype; } gp;

/* ---- the voices */
/* a recording as a voice reads it: its ADPCM blocks decoded 28 at a time, the predictor carried on; on until a
 * one-shot ends */
typedef struct {
    const dmk_sample_t *s;
    uint32_t ph, inc, inc0;
    int32_t a, b, s1, s2, dc;    /* dc: the step at the last wrap, fading (a loop set anywhere jumps there) */
    uint16_t blk, end, la;       /* la: where it loops back to */
    int16_t q1, q2;              /* the decoder's state there (a set loop's: taken as it first passes) */
    uint8_t bi, loop, on;        /* loop: 0 none, 1 the recording's, 2 set */
    int16_t buf[28];
    uint32_t vibrato;                /* JSM  9 Hz pitch LFO phase for square layer */
} strm_t;
typedef struct {
    strm_t m, l;                       /* the sound's recording; its layer's (l.on: blended in) */
    uint32_t age, rng;
    //uint32_t sq_ph, sq_inc, sq_inc0;   /* square oscillator phase (Q32), active & base increment */
    //uint32_t vibrato;                /* 9 Hz pitch LFO phase for square layer */
    int32_t env, lp, bp, lp2, bp2, lastv;   /* lastv: its last sample out, for a steal's fade */
    int32_t ltp, lhp, lhpe, gl, vg;         /* lhp/lhpe: low-cut ~200 Hz du bruit de layer */
    int16_t drift, dgoal, det;         /* MOTION's drift, its goal, the note's own detune (cents Q4) */
    int16_t kcut;                      /* the cutoff's offset for this note: velocity and the key's tracking, indexes */
    uint8_t lay, lmode;                /* lay: layer is active; lmode: LSRC_SAMPLE / LSRC_NOISE / LSRC_SQUARE */
    uint16_t blocks;                   /* blocks since the note began: vibrato's fade-in */
    uint8_t stage, note, sy, on, src, vel;   /* stage: 0 silent, 1 attack, 2 decay and sustain, 3 release */
} voice_t;
static voice_t vc[DMK_VOICES];
/* the render's passes: up to VB_MAX frames, the voices first, then each synth's chain in place, vbuf[0] its left after,
 * vbuf[1] its right */
#define VB_MAX 256
static int32_t vbuf[2][DMK_SYNTHS][VB_MAX] POOL;

static uint32_t vc_clock;
/* who started a voice: the keys, a roll, the chord machine; a note off ends only its own source's (the progression's
 * chord change never cuts a note the hands hold, nor the reverse) */
enum { SRC_KEY, SRC_ROLL, SRC_CHORD, SRC_ARP, SRC_MIDI };   /* (MIDI in's: never sent back out, or a loop sang on) */
static int arp_take(int sy, int n, int vel);            /* (dmk_seq.c: a synth's arp takes its notes, plays them its way) */
static int arp_drop(int sy, int n);
static int32_t vc_tail[DMK_SYNTHS];                     /* a stolen voice's last level, fading out (~1.5 ms) */
/* MIDI out (dmk_midi_take; GLO's MIDI row): the notes each synth starts and ends on its channel (1-3), and the clock
 * while playing, queued for the platform to send from its loop */
#define MQ_LEN 128u
static uint8_t mq[MQ_LEN][3];
static uint32_t mq_w, mq_r;
static uint8_t midi_out, midi_chans, clock_ext;         /* out: bit 0 notes, bit 1 the clock; in: by channel; the clock in */
static void mq_put(int st, int d1, int d2)
{
    if (mq_w - mq_r >= MQ_LEN) return;                  /* nobody reading: dropped, not blocking */
    mq[mq_w % MQ_LEN][0] = (uint8_t)st; mq[mq_w % MQ_LEN][1] = (uint8_t)(d1 & 127); mq[mq_w % MQ_LEN][2] = (uint8_t)(d2 & 127);
    mq_w++;
}
/* the song's fades (dmk_seq.c sets them): the synths' share of the mix, Q15, and its step a block; the spaces' tails
 * are left to ring */
static int32_t mix_g = 32768, mix_dg, mix_next;          /* mix_next: the fade after this one ends (0: none) */
/* the machine's state for GLO: the platform's load (dmk_status) and the samples the rider turned down (the limiter
 * bending it: what sounds like overload) */
static struct { uint8_t cpu, core2, screen, on; uint32_t shorts, loud; } sys;

static const int8_t ADPCM_F[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};

/* Square oscillator helpers (PolyBLEP 2 points, Q15 output, T_INC @ 44.1 kHz Q32) */
static uint32_t square_inc_from_note(int note, int tune, int fine)
{
    int n = note + tune;
    int c = fine;
    int st;
    uint32_t inc;
    if (c > 50) { n += 1; c -= 100; }
    else if (c < -50) { n -= 1; c += 100; }
    c = clampi(c, -50, 50);
    if (n < 0) {
        st = clampi(n, -48, 48);
        inc = mulu16(T_INC[0], T_SEMI[st + 48]);
    } else if (n > 127) {
        st = clampi(n - 127, -48, 48);
        inc = mulu16(T_INC[127], T_SEMI[st + 48]);
    } else {
        inc = T_INC[n];
    }
    return mulu16(inc, T_CENT[50 + c]);
}
void square_start(strm_t *o, int note, int tune, int fine) {
    o->ph = 0;
    o->vibrato = 0; //o->rng;
    o->inc = o->inc0 = square_inc_from_note(note, tune, fine);
    /*o->sq_ph = 0;
    o->vibrato = o->rng;
    o->sq_inc = o->sq_inc0 = (o->lmode == LSRC_SQUARE) ? square_inc_from_note(n, p->tune, p->fine) : 0;*/
}
static inline int32_t sq_lfo_tri_q15(uint32_t ph)
{
    uint32_t u = ph >> 16; /* 0..65535 */
    if (u < 16384u) return (int32_t)(u * 2);
    if (u < 49152u) return 32768 - (int32_t)((u - 16384u) * 2);
    return -32768 + (int32_t)((u - 49152u) * 2);
}

#if defined(__GNUC__) || defined(__clang__)
#define P5_NOINLINE __attribute__((noinline))
#else
#define P5_NOINLINE
#endif

static P5_NOINLINE uint32_t mul_u32_q15_noinline(uint32_t a, uint32_t b)
{
    return (uint32_t)(((uint64_t)a * (uint64_t)b) >> 15);
}

static P5_NOINLINE uint32_t div_u32_shl15_noinline(uint32_t num, uint32_t den)
{
    return (uint32_t)((((uint64_t)num) << 15) / (uint64_t)den);
}

static inline uint32_t square_inc_mod(uint32_t inc, uint32_t *lfo_ph)
{
    int32_t lfo = sq_lfo_tri_q15(*lfo_ph);
    int32_t mod_q15 = mul16(lfo, SQ_LFO_DEPTH_Q15);
    uint32_t out;
    *lfo_ph += SQ_LFO_INC;
    if (mod_q15 >= 0) {
        out = inc + mul_u32_q15_noinline(inc, (uint32_t)mod_q15);
    } else {
        uint32_t sub = mul_u32_q15_noinline(inc, (uint32_t)(-mod_q15));
        out = (inc > sub) ? (inc - sub) : 1u;
    }
    return out;
}

static P5_NOINLINE int32_t polyblep_corr_q15(uint32_t t_q16, uint32_t dt_q16)
{
    uint32_t u;
    int32_t x;

    if (dt_q16 == 0u || dt_q16 >= 32768u) return 0;

    if (t_q16 < dt_q16) {
        x = (int32_t)div_u32_shl15_noinline(t_q16, dt_q16);
        if (x > 32767) x = 32767;
        return (x << 1) - mul16(x, x) - 32768;
    }

    u = 65536u - t_q16;
    if (u < dt_q16) {
        x = (int32_t)div_u32_shl15_noinline(u, dt_q16);
        if (x > 32767) x = 32767;
        return 32768 - ((x << 1) - mul16(x, x));
    }

    return 0;
}
static inline int32_t square_next(strm_t *o)
{
    // &o->sq_ph, square_inc_mod(o->sq_inc << p->grit, &o->vibrato)
    uint32_t inc = square_inc_mod(o->inc, &o->vibrato);
    uint32_t p = o->ph;
    uint32_t dt_q16 = inc >> 16;
    int32_t s = (p < 0x80000000u) ? 32767 : -32767;

    if (dt_q16 && dt_q16 < 32768u) {
        uint32_t p2 = p + 0x80000000u;
        s += polyblep_corr_q15(p >> 16, dt_q16);
        s -= polyblep_corr_q15(p2 >> 16, dt_q16);
    }

    o->ph = p + inc;
    s = clampi(s, -32767, 32767);
    return mul16(s, SQ_GAIN_Q15);
}

/* a block of 28 samples from its 16 bytes, the predictor's state carried on */
static void blk_decode(strm_t *o)
{
    const uint8_t *d = o->s->data + (uint32_t)o->blk * 16u;
    int f = d[0] >> 4, sh = d[0] & 15, i;
    int32_t f0 = ADPCM_F[f > 4 ? 0 : f][0], f1 = ADPCM_F[f > 4 ? 0 : f][1], s1 = o->s1, s2 = o->s2;
    for (i = 0; i < 28; i++) {
        int32_t q = (d[2 + (i >> 1)] >> ((i & 1) * 4)) & 15, v;
        if (q & 8) q -= 16;
        v = sat16(((q * 4096) >> sh) + ((s1 * f0 + s2 * f1 + 32) >> 6));
        o->buf[i] = (int16_t)v;
        s2 = s1; s1 = v;
    }
    o->s1 = s1; o->s2 = s2;
}

/* a block after the last: back to the loop's start (its state too), the step there to fade; or, passing a set loop's
 * start, its state taken */
static void strm_wrap(strm_t *o)
{
    int32_t last = o->buf[27];
    o->blk = o->la; o->s1 = o->q1; o->s2 = o->q2;
    blk_decode(o);
    o->dc += last - o->buf[0];
}
static int32_t strm_out(strm_t *o)
{
    int32_t v = o->buf[o->bi++];
    if (o->dc) { v += o->dc; o->dc = o->dc * 31 / 32; }   /* (~1 ms: no click where a set loop jumps) */
    return v;
}
static int32_t smp_next(strm_t *o)
{
    if (o->bi >= 28) {
        if (++o->blk >= o->end) {
            if (!o->loop) { o->on = 0; return 0; }
            strm_wrap(o);
        } else {
            if (o->blk == o->la && o->loop == 2) { o->q1 = (int16_t)o->s1; o->q2 = (int16_t)o->s2; }
            blk_decode(o);
        }
        o->bi = 0;
    }
    return strm_out(o);
}
/* the sound's own recording: as smp_next, and its end (a one-shot's) ends the voice */
static int32_t smp_next_m(voice_t *v)
{
    strm_t *o = &v->m;

    if (!o->loop && o->blk + 1u >= o->end && o->bi < 28) {   /* a one-shot's last block faded out (LOOP off on a
                                                           looped recording cut it at up to -12 dBFS: a click) */
        int32_t r = o->buf[o->bi] * (28 - o->bi) / 28;
        o->bi++;
        return r;
    }
    if (o->bi >= 28) {
        if (o->blk + 1u >= o->end) {
            if (!o->loop) {                             /* a one-shot's end: the voice's, unless its layer still sounds */
                o->on = 0; o->blk = o->end;
                if (!(v->lay && v->lmode == LSRC_SAMPLE && v->l.on)) { v->stage = 0; v->env = 0; }
                return 0;
            }
            strm_wrap(o);
        } else {
            if (++o->blk == o->la && o->loop == 2) { o->q1 = (int16_t)o->s1; o->q2 = (int16_t)o->s2; }
            blk_decode(o);
        }
        o->bi = 0;
    }
    return strm_out(o);
}

/* a voice's step: at most four of the recording's samples an output sample. Two octaves up from where it was recorded
 * is as high as a note reads (past it the recording aliases into noise, and each step decodes more: CPU grew with the
 * transposition, 16 x at the top) */
#define INC_MAX (4u << 16)
/* a stream at the start of recording s, for note n moved by tune semitones and fine cents, from block start; loops 0
 * once, 1 the recording's own loop (if it has one), 2 the blocks la to lb (LOOP: Set, the Loop row's) */
static void strm_start(strm_t *t, const dmk_sample_t *s, int n, int tune, int fine, int loops, int start, int la, int lb)
{
    int c = fine - s->cents, k;                         /* the cents to move it, -100..100: past half a semitone, the
                                                           semitone carried (clamped, FINE stopped at the recording's
                                                           own cents) */
    uint32_t inc;
    k = n - s->root + tune + (c > 50 ? 1 : c < -50 ? -1 : 0);
    c -= c > 50 ? 100 : c < -50 ? -100 : 0;
    k = clampi(k, -48, 48);
    inc = mulu16(s->rate_q16, T_SEMI[k + 48]);
    inc = mulu16(inc, T_CENT[50 + c]);
    t->inc = t->inc0 = inc > INC_MAX ? INC_MAX : inc;
    t->s = s;
    t->loop = (uint8_t)(loops == 2 ? 2 : s->loops && loops);   /* LOOP OFF: a looped sample plays through once */
    t->end = (uint16_t)(loops == 2 ? lb : t->loop ? s->loop1 : s->blocks);
    t->la = (uint16_t)(loops == 2 ? la : s->loop0);
    t->q1 = loops == 2 ? 0 : s->ls1; t->q2 = loops == 2 ? 0 : s->ls2;
    t->dc = 0;
    t->blk = (uint16_t)(start < t->end - 1 ? start : 0);
    t->s1 = t->s2 = 0;
    t->on = 1;
    blk_decode(t);
    t->bi = 0;
    t->a = smp_next(t);
    t->b = smp_next(t);
    t->ph = 0;
}

/* the LFO, a synth's: its phase, its random value, its smoothed output, blocks since the phrase began; and each
 * block's value with its depth and fade (lfo_c), and the depth alone (lfo_g), Q15, which both cores read */
static struct { uint32_t ph, rng, sstep, poff; int32_t hold, sm, gs, fade, lv, pl, pr, cut, pit; uint8_t rst; } lfo[DMK_SYNTHS];
static int16_t lfo_c[DMK_SYNTHS][16], lfo_g[DMK_SYNTHS][16];   /* VB_MAX / DMK_SUB blocks a run */
/* and what the voices take from it a block, slewed so a target changed glides: the cutoff's offset (indexes), the
 * pitch's (cents Q4) */
static int16_t lfo_cut[DMK_SYNTHS][16];
static int32_t lfo_pit[DMK_SYNTHS][16];
static uint8_t syn_last[DMK_SYNTHS];                    /* each synth's last note + 1, for the glide (0: none yet) */

static void note_on_vel(int sy, int n, int src, int vel)
{
    int i, best = -1, first = 1;
    uint32_t oldest = 0xFFFFFFFFu;
    int32_t quiet = 0x7FFFFFFF, st;
    const synth_t *p = &syn[sy];
    voice_t *o;
    if (n < 0 || n > 127 || sy < 0 || sy >= DMK_SYNTHS) return;
    vel = clampi(vel, 1, 127);
    if (src != SRC_ARP && arp_take(sy, n, vel)) return;   /* the ARP's: the note into its pool, it plays them */
    for (i = 0; i < DMK_VOICES; i++) if (vc[i].stage && vc[i].sy == sy) first = 0;
    if (first) {                                        /* a phrase begins (from silence): the LFO's fade from nothing,
                                                           its phase too (synced: from here, lfo_sync) */
        lfo[sy].fade = 0;
        if (p->lretrig) { lfo[sy].ph = 0; lfo[sy].rst = 1; }
    }
    {   /* a silent voice; at a heavy load (the platform's CPU past 85%), eight at most sounding: a note more takes one
         * (a dense jam ran the first core dry: a player's clicks) */
        int on = 0;
        for (i = 0; i < DMK_VOICES; i++) on += vc[i].stage != 0;
        if (sys.cpu < 85 || on < 8) for (i = 0; i < DMK_VOICES; i++) if (vc[i].stage == 0) { best = i; break; }
    }
    if (best < 0) {                                     /* else the quietest released one, else the oldest held */
        for (i = 0; i < DMK_VOICES; i++) if (vc[i].stage && !vc[i].on && vc[i].env < quiet) { quiet = vc[i].env; best = i; }
        if (best < 0) for (i = 0; i < DMK_VOICES; i++) if (vc[i].stage && vc[i].age < oldest) { oldest = vc[i].age; best = i; }
        if (best < 0) best = 0;                         /* (none sounding: the cap at none) */
        vc_tail[vc[best].sy] += vc[best].lastv;         /* what it was sounding fades out, not cut */
    }
    o = &vc[best];
    st = p->start;
    if (p->ltarget == LT_START && p->ldepth) {          /* the LFO moves where each note starts, around START, faded */
        const dmk_sample_t *sm = &DMK_SAMPLES[p->smp < DMK_SAMPLES_N ? p->smp : 0];
        int32_t v = (lfo[sy].sm * lfo[sy].gs) >> 15, end = p->loops == 2 ? p->lb : sm->loops && p->loops ? sm->loop1 : sm->blocks;
        st = clampi(st + ((v * ((sm->loops ? sm->loop0 : sm->blocks) / 2)) >> 15), 0, end - 2);
    }
    /* JSM */
    uint8_t base_smp = p->smp < DMK_SAMPLES_N ? p->smp : 0;
    int kit_mode = (KIT_START + NKIT_SAMPLES <= DMK_SAMPLES_N &&
                    base_smp >= KIT_START &&
                    base_smp < (KIT_START + NKIT_SAMPLES));
    const dmk_sample_t *sm = &DMK_SAMPLES[base_smp];

    if (kit_mode) {
        int rel = (int)n - 53; /* Fa MIDI (F3) comme point de départ */
        int slot = rel % NKIT_SAMPLES;
        int oct = rel / NKIT_SAMPLES;
        if (slot < 0) {
            slot += NKIT_SAMPLES;
            oct -= 1;
        }
        sm = &DMK_SAMPLES[KIT_START + slot];
        n = 53 + oct * 12;
    } else {
        sm = &DMK_SAMPLES[base_smp];
    }
    strm_start(&o->m, sm, n, p->tune, p->fine, p->loops, st, p->la, p->lb);

    o->l.on = 0;
    o->lmode = synth_layer_mode(p);
    o->lay = (uint8_t)(p->lblend != 0);
    o->lhp = o->lhpe = 0;
    if (o->lay) {
        if (o->lmode == LSRC_SAMPLE) {
            strm_start(&o->l, &DMK_SAMPLES[p->lsmp < DMK_SAMPLES_N ? p->lsmp : 0],
                n, p->tune + p->ltune, p->fine, p->lloops, 0, 0, 0);
        } else if (o->lmode == LSRC_SQUARE) {
            square_start(&o->l, n, p->tune, p->fine);
        }
    }
    o->ltp = 0;
    o->rng = o->rng * 1664525u + 1013904223u + (uint32_t)n;
    o->det = p->motion == FO_DRIFT ? (int16_t)((int32_t)((o->rng >> 16) % 801u) - 400) * p->ok[1] / 127 : 0;
    o->drift = o->dgoal = 0;
    o->blocks = 0;
    /* VOICE: glide from the synth's last note; velocity to the level (a square law) and the cutoff; the key's tracking */
    o->gl = p->glide && syn_last[sy] ? clampi((syn_last[sy] - 1 - n) * 1600, -48 * 1600, 48 * 1600) : 0;
    syn_last[sy] = (uint8_t)(n + 1);
    o->vel = (uint8_t)vel;
    o->vg = 32768 - p->vel * (32768 - vel * vel * 2) / 127;
    o->kcut = (int16_t)(-(p->vel * (127 - vel) * 48 / 16129) + (((n - 60) * p->track) >> 8));
    o->env = 0; o->stage = 1;
    o->lp = o->bp = o->lp2 = o->bp2 = 0;
    o->note = (uint8_t)n; o->sy = (uint8_t)sy; o->on = 1; o->age = vc_clock++; o->src = (uint8_t)src; o->lastv = 0;
    if (midi_out & 1u && src != SRC_MIDI) mq_put(0x90 | sy, n, vel);
}
#define VEL_KEY 100                                     /* the keys' velocity, as the roll writes it */
static void note_on_src(int sy, int n, int src) { note_on_vel(sy, n, src, VEL_KEY); }

/* a note off: one voice, the oldest of that note from that source (a second key, an octave apart, or a chord sharing
 * a note, keeps its own: letting one go cut the other) */
static void note_off_src(int sy, int n, int src)
{
    int i, best = -1;
    uint32_t oldest = 0xFFFFFFFFu;
    for (i = 0; i < DMK_VOICES; i++)
        if (vc[i].on && vc[i].note == n && vc[i].sy == sy && vc[i].src == src && vc[i].age < oldest) { oldest = vc[i].age; best = i; }
    /* its own voice first; none, one the arp took (the arp asked first ate another's off: a key held as the arp came on
     * stuck, its pitch in the pool from the roll) */
    if (best < 0 && src != SRC_ARP && sy >= 0 && sy < DMK_SYNTHS && arp_drop(sy, n)) return;
    if (midi_out & 1u && src != SRC_MIDI && n >= 0 && n < 128) mq_put(0x80 | sy, n, 0);
    if (best >= 0) { vc[best].on = 0; if (vc[best].stage) vc[best].stage = 3; }
}
static void note_on_s(int sy, int n) { note_on_src(sy, n, SRC_KEY); }   /* the keys' */
static void note_off_s(int sy, int n) { note_off_src(sy, n, SRC_KEY); }

/* the filter: a Chamberlin state-variable, one stage or two; its products past 32 bits (resonance runs past 16 bits)
 * in halves (f under 2^16, q 2^15 at most, the states held at 2^20) */
static inline int32_t svf_step(int32_t *lp, int32_t *bp, int32_t x, int32_t f, int32_t q, int32_t *hp_out)
{
    int32_t hp;
    *lp += mulc(f, *bp, 15);
    hp = x - *lp - mulc(q, *bp, 14);
    *bp += mulc(f, hp, 15);
    *lp = clampi(*lp, -(1 << 20), 1 << 20);
    *bp = clampi(*bp, -(1 << 20), 1 << 20);
    *hp_out = hp;
    return *lp;
}