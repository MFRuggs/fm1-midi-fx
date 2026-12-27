/* SPDX-License-Identifier: MPL-2.0 */
/* The MIDI effects core (fxcore.h): see there. Everything a note can go through, in the order it happens:
 * the settings as the LFOs leave them, then chance (does it play), pitch (scale lock, random transpose,
 * octaves), velocity, timing (swing, jitter, drag), then stutter or a plain note with its gate or slide, then harmony. */
#include "fxcore.h"

static void fx_zero(void *p, uint32_t n)      /* (no libc on the FM-1) */
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}
static void fx_copy(void *d, const void *s, uint32_t n)
{
    uint8_t *o = (uint8_t *)d;
    const uint8_t *i = (const uint8_t *)s;
    while (n--)
        *o++ = *i++;
}

static const uint8_t SCALES[FX_SCALE_N][8] = {
    {7, 0, 2, 4, 5, 7, 9, 11},   /* major */
    {7, 0, 2, 3, 5, 7, 8, 10},   /* natural minor */
    {7, 0, 2, 3, 5, 7, 9, 10},   /* dorian */
    {5, 0, 2, 4, 7, 9},          /* major pentatonic */
    {5, 0, 3, 5, 7, 10},         /* minor pentatonic */
    {7, 0, 2, 3, 5, 7, 8, 11},   /* harmonic minor */
};
static const uint8_t SPEED_KEEP[FX_SPEED_1] = {16, 12, 8, 6, 4, 3, 2};
static const uint8_t DIV_PULSES[FX_DIV_N] = {12, 6, 4, 3};   /* of 24 to a quarter note */
static const uint8_t GATE_PULSES[FX_GATE_N] = {0, 3, 6, 12, 24, 48, 96};
/* harmony: how many notes, then each one's distance in scale steps */
static const int8_t HSTEP[FX_HARM_N][4] = {
    {0, 0, 0, 0}, {1, 2, 0, 0}, {1, 4, 0, 0}, {1, 5, 0, 0}, {1, 7, 0, 0}, {2, 2, 4, 0},
    {1, 3, 0, 0}, {1, 6, 0, 0}, {1, 8, 0, 0}, {2, 4, 9, 0}, {3, 2, 4, 6}, {1, 0, 0, 0},
};

/* the LFO periods, in beats (24 clock pulses each) */
static const uint16_t RATE_PULSES[FX_RATE_N] = {6, 12, 24, 48, 96, 192, 384, 768, 1536, 2304, 2880, 3072, 4608, 6144, 12288};
const char *const fx_rate_name[FX_RATE_N] = {"1/4", "1/2", "1", "2", "4", "8", "16", "32", "64", "96", "120", "128",
                                             "192", "256", "512"};
const char *const fx_shape_name[FX_SHAPE_N] = {"SINE", "TRIANGLE", "RAMP UP", "RAMP DOWN", "SQUARE", "S&H", "SMOOTH RND",
                                               "STAIRS"};

/* the settings an LFO can move: the byte's place in fx_cfg and its range */
#define OFS(m) ((uint8_t)__builtin_offsetof(fx_cfg, m))
typedef struct { uint8_t off, lo, hi; } target_t;
static const target_t TG[FX_TARGET_N] = {
    {0, 0, 0},
    {OFS(chance), 0, 100}, {OFS(vel_rand), 0, 64}, {OFS(oct_pct), 0, 100}, {OFS(stut_pct), 0, 100},
    {OFS(stut_n), 2, 8}, {OFS(stut_div), 0, FX_DIV_N - 1}, {OFS(stut_decay), 0, 100}, {OFS(climb), 0, 24},
    {OFS(hit_pct), 0, 100}, {OFS(harm_pct), 0, 100}, {OFS(harm_mode), 0, FX_HARM_N - 1}, {OFS(harm_vel), 10, 100},
    {OFS(accent), 0, 100}, {OFS(ghost), 0, 100}, {OFS(vel_bias), 0, 127}, {OFS(rt_range), 0, 12},
    {OFS(rt_pct), 0, 100}, {OFS(swing), 0, 75}, {OFS(jitter), 0, 40}, {OFS(drag), 0, 40}, {OFS(strum), 0, 80},
    {OFS(gate_len), 0, FX_GATE_N - 1}, {OFS(gate_rnd), 0, 100}, {OFS(slide_pct), 0, 100}, {OFS(root), 0, 11},
    {OFS(scale), 0, FX_SCALE_N - 1}, {OFS(fill_every), 0, 8},
};
const char *const fx_target_name[FX_TARGET_N] = {
    "NONE", "PLAY %", "VELOCITY RND", "OCTAVE JUMP", "STUTTER %", "HITS", "STUTTER RATE", "FADE", "CLIMB",
    "HIT CHANCE", "HARM CHANCE", "HARM MODE", "HARM LEVEL", "ACCENT", "GHOST", "VELOCITY", "TRANSPOSE",
    "TRANSPOSE %", "SWING", "JITTER", "DRAG", "STRUM", "GATE LENGTH", "GATE RND", "SLIDE %", "ROOT", "SCALE",
    "FILL EVERY",
};

void fx_defaults(fx_cfg *c)
{
    uint32_t i;
    fx_zero(c, sizeof *c);
    c->chance = 100;
    c->oct_range = 1;
    c->stut_n = 4;
    c->stut_div = 1;
    c->stut_decay = 15;
    c->stut_ext = 1;
    c->harm_mode = FX_HARM_OFF;
    c->harm_pct = 100;
    c->harm_dest = FX_HDEST_OUT;
    c->vel_bias = 64;
    c->climb = 12;
    c->hit_pct = 100;
    c->harm_vel = 85;
    for (i = 0; i < FX_LFO_N; i++) {
        c->lfo[i].rate = 7;              /* 32 beats */
        c->lfo[i].depth = 50;
    }
}

void fx_init(fx_t *f, fx_emit_fn emit, void *ctx, uint32_t seed)
{
    uint32_t i;
    fx_zero(f, sizeof *f);
    fx_defaults(&f->cfg);
    f->emit = emit;
    f->ctx = ctx;
    f->rng = seed ? seed : 0x2545F491u;
    f->pulse_q8 = 5333u;                 /* 120 bpm until a clock says otherwise */
    f->pos = -1;
    f->speed = FX_SPEED_1;
    f->speed_pct = 100;
    f->speed_len = 75;
    f->chaos_wave = 100;
    f->grain_size = 40;
    f->grain_spray = 4;
    for (i = 0; i < 128u; i++) {
        f->main_note[i] = -1;
        f->harm_note[i][0] = f->harm_note[i][1] = f->harm_note[i][2] = -1;
    }
}

static uint32_t rnd(fx_t *f, uint32_t n)
{
    uint32_t x = f->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    f->rng = x;
    return n ? (x >> 8) % n : 0u;
}
static int roll(fx_t *f, int pct)
{
    uint32_t r = rnd(f, 100u);
    return pct > 0 && (pct >= 100 || (int)r < pct);
}
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int floordiv(int a, int b)
{
    int q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

int fx_harmonize(const fx_cfg *c, int note, int steps)
{
    const uint8_t *s = SCALES[c->scale < FX_SCALE_N ? c->scale : 0];
    int len = s[0], pc = ((note - (int)c->root) % 12 + 12) % 12, d = 0, i, idx, oct, out;
    for (i = 0; i < len; i++)
        if (s[1 + i] <= pc)
            d = i;
    idx = d + steps;
    oct = floordiv(idx, len);
    out = (note - pc) + oct * 12 + s[1 + (idx - oct * len)];
    return out >= 0 && out <= 127 ? out : -1;
}

/* ----------------------------------------------------------------- LFOs --- */
uint32_t fx_rate_pulses(unsigned rate) { return RATE_PULSES[rate < FX_RATE_N ? rate : FX_RATE_N - 1u]; }

static int hash1000(uint32_t cycle, uint32_t i)    /* the same random value for a given cycle: -1000..1000 */
{
    uint32_t x = cycle * 2654435761u + i * 40503u + 12345u;
    x ^= x >> 15;
    x *= 2246822519u;
    x ^= x >> 13;
    x *= 3266489917u;
    x ^= x >> 16;
    return (int)((x >> 8) % 2001u) - 1000;
}

int fx_lfo_value(const fx_t *f, int32_t now, unsigned i)
{
    const fx_lfo *l = &f->cfg.lfo[i];
    uint32_t P = fx_rate_pulses(l->rate), p, cycle, ph;
    int x;
    if (f->have_pulse && f->pos >= 0)
        p = (uint32_t)f->pos;
    else                                  /* no clock yet: its own time, at the tempo it knows */
        p = ((uint32_t)now % 1000000u) * 16u / ((f->pulse_q8 >> 4) ? (f->pulse_q8 >> 4) : 1u);
    p += P * (l->phase % 100u) / 100u;
    cycle = p / P;
    ph = (p % P) * 1024u / P;             /* 0..1023 through the cycle */
    switch (l->shape) {
    case FX_SHAPE_SINE:                   /* two parabolas: close enough to a sine for a modulator */
        if (ph < 512u)
            return (int)(ph * (512u - ph) * 1000u / 65536u);
        return -(int)((ph - 512u) * (1024u - ph) * 1000u / 65536u);
    case FX_SHAPE_TRI:
        return ph < 512u ? -1000 + (int)ph * 1000 / 256 : 1000 - ((int)ph - 512) * 1000 / 256;
    case FX_SHAPE_UP:
        return -1000 + (int)ph * 2000 / 1024;
    case FX_SHAPE_DOWN:
        return 1000 - (int)ph * 2000 / 1024;
    case FX_SHAPE_SQUARE:
        return ph < 512u ? 1000 : -1000;
    case FX_SHAPE_SH:
        return hash1000(cycle, i);
    case FX_SHAPE_SMOOTH: {
        int a = hash1000(cycle, i), b = hash1000(cycle + 1u, i), t = (int)ph * 1000 / 1024;
        int sm = t * t / 1000 * (3000 - 2 * t) / 1000;
        return a + (b - a) * sm / 1000;
    }
    default:                              /* stairs: eight steps up */
        x = (int)(ph / 128u);
        return -1000 + x * 2000 / 7;
    }
}

/* the settings for this note: as set, then moved by the LFOs */
/* one LFO's push on its setting, from the value it has so far */
static uint8_t lfo_push(const fx_t *f, int32_t now, unsigned i, uint8_t was)
{
    const fx_lfo *l = &f->cfg.lfo[i];
    const target_t *t = &TG[l->target];
    int v = fx_lfo_value(f, now, i);
    int n = l->pol == FX_POL_UP ? (v + 1000) / 2 : l->pol == FX_POL_DOWN ? -(v + 1000) / 2 : v;
    return (uint8_t)clampi((int)was + n * (int)l->depth * ((int)t->hi - (int)t->lo) / 100000, t->lo, t->hi);
}

int fx_modulated(const fx_t *f, int32_t now, uint32_t off)
{
    unsigned i;
    int v = -1;
    for (i = 0; i < FX_LFO_N; i++) {
        const fx_lfo *l = &f->cfg.lfo[i];
        if (l->target == 0 || l->target >= FX_TARGET_N || l->depth == 0 || TG[l->target].off != off)
            continue;
        v = lfo_push(f, now, i, v < 0 ? ((const uint8_t *)&f->cfg)[off] : (uint8_t)v);
    }
    return v;
}

static void effective(const fx_t *f, int32_t now, fx_cfg *c)
{
    unsigned i;
    fx_copy(c, &f->cfg, sizeof *c);
    for (i = 0; i < FX_LFO_N; i++) {
        const fx_lfo *l = &f->cfg.lfo[i];
        uint8_t *p;
        if (l->target == 0 || l->target >= FX_TARGET_N || l->depth == 0)
            continue;
        p = (uint8_t *)c + TG[l->target].off;
        *p = lfo_push(f, now, i, *p);
    }
    c->stut_pct = (uint8_t)clampi(c->stut_pct + f->game.stut, 0, 100);
    c->oct_pct = (uint8_t)clampi(c->oct_pct + f->game.oct, 0, 100);
    if (f->game.harm) {
        c->harm_dest = FX_HDEST_OUT;     /* the game's harmony is for the synth, never the FM-1's own voice */
        if (c->strum < 60)
            c->strum = 60;               /* a mono synth: the notes one after the other */
        if (c->harm_mode == FX_HARM_OFF) {
            c->harm_mode = FX_HARM_5TH;
            c->harm_pct = f->game.harm;
        } else {
            c->harm_pct = (uint8_t)clampi(c->harm_pct + f->game.harm, 0, 100);
        }
    }
    if (f->game.zone == FX_ZONE_LOW)
        c->gate_len = 2;                 /* 1/16: clipped */
    else if (f->game.zone == FX_ZONE_HIGH)
        c->slide_pct = (uint8_t)clampi(c->slide_pct + 60, 0, 100);
    c->chance = (uint8_t)(c->chance * (100 - f->game.drop) / 100);
}

/* ------------------------------------------------------------ sending --- */
/* every note-on sent is counted, and a note-off only goes if one is owed: no stray offs, no missing ones */
static void emit1(fx_t *f, int on, int ch, int note, int vel, int bit)
{
    uint8_t *l = &f->live[bit == FX_DEST_OUT ? 0 : 1][note];
    if (on) {
        if (*l < 255u)
            (*l)++;
    } else {
        if (!*l)
            return;
        (*l)--;
    }
    f->emit(f->ctx, on, ch, note, vel, bit);
}

static void put(fx_t *f, int on, int note, int vel, int dest, int ch)
{
    int c = f->cfg.out_ch ? f->cfg.out_ch - 1 : ch;
    if (dest & FX_DEST_OUT)
        emit1(f, on, c, note, vel, FX_DEST_OUT);
    if (dest & FX_DEST_LOCAL)
        emit1(f, on, c, note, vel, FX_DEST_LOCAL);
}

static int schedule(fx_t *f, int32_t due, int on, int note, int vel, int owner, int dest, int kind)
{
    int i;
    for (i = 0; i < FX_PEND; i++) {
        fx_pend *p = &f->pend[i];
        if (p->used)
            continue;
        p->used = 1;
        p->due = due;
        p->on = (uint8_t)on;
        p->note = (uint8_t)note;
        p->vel = (uint8_t)vel;
        p->owner = (uint8_t)owner;
        p->ch = f->ch_in[owner];
        p->dest = (uint8_t)dest;
        p->last = 0;
        p->kind = (uint8_t)kind;
        return i;
    }
    return -1;
}

/* the note's own sound, now or when its time comes; the index of what was scheduled, or -1 */
static int play_main(fx_t *f, int32_t now, int32_t t, int on, int pitch, int vel, int owner)
{
    if (t <= now) {
        put(f, on, pitch, vel, FX_DEST_OUT, f->ch_in[owner]);
        f->sounding[owner] = (uint8_t)on;
        return -1;
    }
    return schedule(f, t, on, pitch, vel, owner, FX_DEST_OUT, FXK_MAIN);
}

static void harm_off(fx_t *f, int note)
{
    int i;
    for (i = 0; i < 3; i++)
        if (f->harm_note[note][i] >= 0) {
            put(f, 0, f->harm_note[note][i], 0, f->harm_dst[note], f->ch_in[note]);
            f->harm_note[note][i] = -1;
        }
}

/* the note and its harmony let go at time t, on their own */
static void release_at(fx_t *f, int note, int32_t t)
{
    int i;
    if (f->main_note[note] >= 0)
        schedule(f, t, 0, f->main_note[note], 0, note, FX_DEST_OUT, FXK_REL);
    for (i = 0; i < 3; i++)
        if (f->harm_note[note][i] >= 0) {
            schedule(f, t, 0, f->harm_note[note][i], 0, note, f->harm_dst[note], FXK_HARM);
            f->harm_note[note][i] = -1;
        }
}

/* silence everything an input note owns: the offs that were waiting go now, waiting ons are dropped */
static void stop_note(fx_t *f, int note)
{
    int i;
    for (i = 0; i < FX_PEND; i++) {
        fx_pend *p = &f->pend[i];
        if (!p->used || p->owner != note)
            continue;
        if (!p->on)
            put(f, 0, p->note, 0, p->dest, p->ch);
        p->used = 0;
    }
    if (f->sounding[note] && f->main_note[note] >= 0)
        put(f, 0, f->main_note[note], 0, FX_DEST_OUT, f->ch_in[note]);
    f->sounding[note] = 0;
    f->stut[note] = 0;
    f->tied[note] = 0;
    f->gated[note] = 0;
    f->main_note[note] = -1;
    harm_off(f, note);
}

static int snap(const fx_cfg *c, int note)
{
    int s = fx_harmonize(c, note, 0);
    return s < 0 ? note : s;
}

/* chaos: random trouble on top of the settings. It never moves a pitch. */
static void chaos(fx_t *f, fx_cfg *c)
{
    int32_t bar = f->have_pulse && f->pos >= 0 ? f->pos / 96 : (f->chaos_count++ >> 4);
    unsigned d, s, h, md = f->cha_drop, ms = f->cha_stut, mh = f->cha_hit;
    if (f->cha_knob) {                                 /* the knob: the page's mix, scaled; none set, a mix of its own */
        if (!(md | ms | mh)) {
            md = 50;
            ms = 70;
            mh = 100;
        }
        md = md * f->cha_amount / 100u;
        ms = ms * f->cha_amount / 100u;
        mh = mh * f->cha_amount / 100u;
    }
    unsigned gc = f->game.chaos;
    if (!f->cha_wander) {
        f->chaos_wave = 100;
    } else if (bar != f->chaos_bar) {                  /* a new bar: a new strength */
        f->chaos_wave = (uint8_t)(100u - rnd(f, f->cha_wander + 1u));
    }
    f->chaos_bar = bar;
    d = md * f->chaos_wave / 100u;
    s = ms * f->chaos_wave / 100u + gc / 2u;
    h = mh * f->chaos_wave / 100u + gc;
    s = s > 100u ? 100u : s;
    h = h > 100u ? 100u : h;
    if (d)                                             /* at the most, three notes in four go missing */
        c->chance = (uint8_t)((unsigned)c->chance * (100u - d * 3u / 4u) / 100u);
    if (s && roll(f, s * 7u / 10u)) {                  /* a roll of its own length and rate */
        c->stut_pct = 100;
        c->stut_n = (uint8_t)(2u + rnd(f, 3u));
        c->stut_div = (uint8_t)rnd(f, FX_DIV_N);
    }
    if (h) {
        if (c->accent < h / 2u)
            c->accent = (uint8_t)(h / 2u);
        if (c->ghost < h * 7u / 10u)
            c->ghost = (uint8_t)(h * 7u / 10u);
        if (roll(f, h / 2u)) {                         /* clipped short */
            c->gate_len = 1;
            c->gate_rnd = c->slide_pct = 0;
        }
    }
}

void fx_note_on(fx_t *f, int32_t now, int ch, int note, int vel)
{
    fx_cfg c;
    int out = note, v = vel, i, d = 0, down, odd, fill, k, stutter = 0, slide = 0, n_h = 0, speed, keep = 1, ratchet = 0;
    unsigned drop_pct;
    int32_t t0, hend, step;
    if (note < 0 || note > 127)
        return;
    effective(f, now, &c);
    chaos(f, &c);
    speed = f->speed;
    if (!f->speed_pct)                                 /* none of the notes: normal speed */
        speed = FX_SPEED_1;
    if (f->have_in && now - f->last_in >= 30)          /* (notes closer than that are one chord) */
        f->in_gap = (uint32_t)(now - f->last_in);
    f->have_in = 1;
    f->last_in = now;
    step = (int32_t)((6u * f->pulse_q8) >> 8);         /* a 1/16 until two notes have been heard */
    if (f->in_gap)                                     /* at most a 1/8: a rest is not a step */
        step = clampi((int)f->in_gap, 1, (int)((12u * f->pulse_q8) >> 8));
    drop_pct = f->speed_pct;
    if (speed == FX_SPEED_1 && f->game.half) {          /* the game's half time: every other note, as often as charged */
        speed = FX_SPEED_HALF;
        drop_pct = f->game.half;
    }
    if (speed < FX_SPEED_1) {                          /* slower: one note in several is kept */
        int every = SPEED_KEEP[speed];                 /* (1/16 keeps 1 in 16 .. HALF 1 in 2) */
        if (f->skip >= every)
            f->skip = 0;
        if (f->skip++ == 0)
            keep = every;
        else if (roll(f, drop_pct))
            return;                                    /* subtracted: the kept note rings over it */
    }
    stop_note(f, note);
    f->held[note] = 1;
    f->ch_in[note] = (uint8_t)(ch & 15);
    down = f->have_pulse && f->pos >= 0 && f->pos % 96 < 6;
    odd = f->have_pulse && f->pos >= 0 && f->pos % 12 >= 6;
    fill = c.fill_every && f->have_pulse && f->pos >= 0 && (f->pos / 96 + 1) % (int)c.fill_every == 0;
    if (!roll(f, c.chance) && !(c.protect && down))
        return;                                       /* a note that does not play: nothing of it, harmony too */

    /* pitch */
    if (c.lock)
        out = snap(&c, out);
    if (c.rt_range && roll(f, c.rt_pct)) {
        out = clampi(out + (int)rnd(f, 2u * c.rt_range + 1u) - (int)c.rt_range, 0, 127);
        if (c.lock)
            out = snap(&c, out);
    }
    if (c.beat_oct && down)
        out = clampi(out + (c.beat_oct == 1 ? 12 : -12), 0, 127);
    if (roll(f, c.oct_pct)) {
        int shift = 12 * (1 + (int)rnd(f, c.oct_range < 1u ? 1u : c.oct_range)) * (rnd(f, 2u) ? 1 : -1);
        if (out + shift >= 0 && out + shift <= 127)
            out += shift;
    }
    if (c.octave) {                  /* the chosen octave; a note pushed off the end comes back by octaves */
        out += 12 * c.octave;
        while (out > 127)
            out -= 12;
        while (out < 0)
            out += 12;
    }

    /* velocity */
    v = vel + ((int)c.vel_bias - 64);
    if (c.vel_rand)
        v += (int)rnd(f, 2u * c.vel_rand + 1u) - (int)c.vel_rand;
    if (roll(f, c.accent))
        v += 35;
    else if (roll(f, c.ghost))
        v = v / 4 + 8;
    v = clampi(v, 1, 127);

    /* time */
    if (c.swing && odd)
        d += (int)(((6u * f->pulse_q8) >> 8) * c.swing / 100u);
    if (c.jitter)
        d += (int)rnd(f, c.jitter + 1u);
    d += c.drag;
    t0 = now + d;
    f->start[note] = t0;
    f->main_note[note] = (int8_t)out;
    if (!f->grain_freeze) {                            /* the grains' material: the last 16 notes played */
        f->hist_note[f->hist_w] = (uint8_t)out;
        f->hist_vel[f->hist_w] = (uint8_t)v;
        f->hist_ch[f->hist_w] = (uint8_t)(ch & 15);
        f->hist_w = (uint8_t)((f->hist_w + 1u) & 15u);
        if (f->hist_n < 16u)
            f->hist_n++;
    }

    if (f->game.pluck && roll(f, f->game.pluck)) {   /* the game: a percussive hit, short and hard, half of them doubled */
        v = clampi(v + 25, 1, 127);
        c.gate_len = 1;                  /* 1/32 */
        c.gate_rnd = c.slide_pct = 0;
        if (rnd(f, 2u)) {                /* a flam: two 1/32 hits */
            c.stut_pct = 100;
            c.stut_n = 2;
            c.stut_div = 3;
            c.climb = 12;
        }
    }

    if (speed <= FX_SPEED_1 && keep == 1 && f->game.rat && roll(f, f->game.rat * 7u / 10u))
        ratchet = 1;                                 /* the game's ratchet: the step hit twice */
    if (ratchet || (speed > FX_SPEED_1 && roll(f, f->speed_pct))) {   /* faster: the step divided into equal hits */
        int n = ratchet ? 2 : speed - FX_SPEED_1 + 1, last = -1, vh = v;
        int32_t gap = step / n < 4 ? 4 : step / n;
        int32_t gate = clampi((int)(gap * f->speed_len / 100), 2, (int)gap - 1);
        stutter = 1;
        f->stut[note] = 2;                                /* (2: the hits finish even if the key is let go) */
        play_main(f, now, t0, 1, out, v, note);
        last = schedule(f, t0 + gate, 0, out, 0, note, FX_DEST_OUT, FXK_MAIN);
        for (i = 1; i < n; i++) {
            vh = clampi(vh * (100 - (int)f->speed_fade) / 100, 1, 127);
            schedule(f, t0 + i * gap, 1, out, vh, note, FX_DEST_OUT, FXK_MAIN);
            last = schedule(f, t0 + i * gap + gate, 0, out, 0, note, FX_DEST_OUT, FXK_MAIN);
        }
        if (last >= 0)
            f->pend[last].last = 1;
    } else if (c.stut_n >= 2u && (fill || roll(f, c.stut_pct))) {   /* a stutter: hit, gate, hit, gate ... */
        int32_t gap = (int32_t)(((uint32_t)DIV_PULSES[c.stut_div % FX_DIV_N] * f->pulse_q8) >> 8), gate;
        int n = clampi(c.stut_n, 2, 8), vh = v, last = -1, climb = (int)c.climb - 12;
        if (gap < 4)
            gap = 4;
        gate = gap / 2 < 2 ? 2 : gap / 2;
        stutter = 1;
        f->stut[note] = 1;
        play_main(f, now, t0, 1, out, v, note);
        last = schedule(f, t0 + gate, 0, out, 0, note, FX_DEST_OUT, FXK_MAIN);
        for (i = 1; i < n; i++) {
            int p;
            vh = clampi(vh * (100 - (int)c.stut_decay) / 100, 1, 127);
            if (!roll(f, c.hit_pct))
                continue;
            p = clampi(out + i * climb, 0, 127);
            schedule(f, t0 + i * gap, 1, p, vh, note, FX_DEST_OUT, FXK_MAIN);
            last = schedule(f, t0 + i * gap + gate, 0, p, 0, note, FX_DEST_OUT, FXK_MAIN);
        }
        if (last >= 0)
            f->pend[last].last = 1;
    } else {
        play_main(f, now, t0, 1, out, v, note);
        slide = roll(f, c.slide_pct);
    }

    /* the harmony: held with the note, a strum apart */
    hend = t0;
    if (c.harm_mode != FX_HARM_OFF && c.harm_mode < FX_HARM_N && roll(f, c.harm_pct)) {
        const int8_t *st = HSTEP[c.harm_mode];
        int sign = c.harm_dir == FX_DIR_UP ? 1 : c.harm_dir == FX_DIR_DOWN ? -1 : (rnd(f, 2u) ? 1 : -1), j;
        int hv = clampi(v * (int)c.harm_vel / 100, 1, 127);
        f->harm_dst[note] = c.harm_dest == FX_HDEST_OUT ? FX_DEST_OUT
                          : c.harm_dest == FX_HDEST_BOTH ? (FX_DEST_OUT | FX_DEST_LOCAL) : FX_DEST_LOCAL;
        n_h = st[0];
        for (j = 0; j < n_h; j++) {
            int h = c.harm_mode == FX_HARM_DRONE ? 36 + (int)c.root + 12 * c.octave
                  : f->game.harm && f->cfg.harm_mode == FX_HARM_OFF ? out + sign * 7   /* the game: a plain fifth, any key */
                  : fx_harmonize(&c, out, sign * st[1 + j]);
            int32_t ht = t0 + (int32_t)c.strum * (j + 1);
            if (h < 0 || h > 127)
                continue;
            f->harm_note[note][j] = (int8_t)h;
            if (ht <= now)
                put(f, 1, h, hv, f->harm_dst[note], ch);
            else
                schedule(f, ht, 1, h, hv, note, f->harm_dst[note], FXK_HARM);
            if (ht > hend)
                hend = ht;
        }
    }

    f->start[note] = hend;                            /* the last of its sounds begins here: a release waits for it */
    if (!stutter) {
        if (keep > 1) {                           /* slowed: the note is stretched over the ones taken out */
            int32_t L = step * keep * f->speed_len / 100;
            release_at(f, note, t0 + L > hend ? t0 + L : hend + 1);
            f->gated[note] = 1;
        } else if (slide) {
            f->tied[note] = 1;                        /* held until the next note starts: the synth slides */
        } else if (c.gate_len && c.gate_len < FX_GATE_N) {
            int32_t L = (int32_t)(((uint32_t)GATE_PULSES[c.gate_len] * f->pulse_q8) >> 8);
            if (c.gate_rnd)
                L += L * ((int)rnd(f, 2u * c.gate_rnd + 1u) - (int)c.gate_rnd) / 100;
            if (L < 5)
                L = 5;
            release_at(f, note, t0 + L > hend ? t0 + L : hend + 1);
            f->gated[note] = 1;
        }
    }
    for (k = 0; k < 128; k++)                         /* notes held for a slide let go just after this one starts */
        if (f->tied[k] && k != note) {
            if (f->main_note[k] >= 0)
                schedule(f, t0 + 12, 0, f->main_note[k], 0, k, FX_DEST_OUT, FXK_REL);
            f->tied[k] = 0;
        }
}

void fx_note_off(fx_t *f, int32_t now, int ch, int note)
{
    (void)ch;
    if (note < 0 || note > 127)
        return;
    f->held[note] = 0;
    if (f->stut[note] == 2 || (f->stut[note] && f->cfg.stut_ext)) {           /* the hits finish on their own; the harmony lets go now */
        harm_off(f, note);
        return;
    }
    if (f->tied[note]) {                              /* a slide: the note stays, its harmony does not */
        harm_off(f, note);
        return;
    }
    if (f->gated[note])                               /* a fixed gate: it lets go on its own */
        return;
    if (!f->stut[note] && f->main_note[note] >= 0) {
        int32_t last_on = f->start[note];
        if (last_on - now > 0) {                      /* a late note whose time has not come: it plays a moment */
            release_at(f, note, last_on + 15);
            f->gated[note] = 1;
            return;
        }
    }
    stop_note(f, note);
}

/* one grain: a short note picked from the recent ones */
static const uint8_t GRAIN_PULSES[7] = { 24, 12, 8, 6, 4, 3, 2 };
static unsigned grain_density(const fx_t *f)  /* the setting, or the game's charge if that is more */
{
    unsigned g = f->game.grain * 6u / 10u;
    return g > f->grain_density ? g : f->grain_density;
}
static uint32_t grain_every(const fx_t *f) { return GRAIN_PULSES[(grain_density(f) - 1u) * 7u / 100u]; }

static void grain(fx_t *f, int32_t now)
{
    int back, idx, p, v, o = 0, slot, ch, n;
    if (!grain_density(f) || !f->hist_n || f->mute)
        return;
    if (!f->grain_freeze && now - f->last_in > 2000)   /* the line has stopped */
        return;
    n = f->grain_spray + 1;
    back = (int)rnd(f, (uint32_t)(n < f->hist_n ? n : f->hist_n));
    idx = (f->hist_w - 1 - back) & 15;
    if (f->grain_oct == 1)
        o = (int)rnd(f, 2u);
    else if (f->grain_oct == 2)
        o = -(int)rnd(f, 2u);
    else if (f->grain_oct == 3)
        o = (int)rnd(f, 3u) - 1;
    p = f->hist_note[idx] + 12 * o;
    if (p < 0 || p > 127)
        p = f->hist_note[idx];
    v = f->hist_vel[idx] * (60 + (int)rnd(f, 41u)) / 100;
    v = clampi(v, 1, 127);
    ch = f->hist_ch[idx];
    slot = schedule(f, now + f->grain_size, 0, p, 0, p, FX_DEST_OUT, FXK_HARM);   /* the off first: */
    if (slot < 0)                                                                 /* no room, no grain */
        return;
    f->pend[slot].ch = (uint8_t)ch;
    put(f, 1, p, v, FX_DEST_OUT, ch);
    f->grain_pitch = (uint8_t)p;
    f->grain_count++;
}

void fx_start(fx_t *f)
{
    f->pos = -1;
    f->skip = 0;                      /* slowing keeps the first note of the sequence */
    f->have_in = 0;
}

void fx_clock(fx_t *f, int32_t now)
{
    if (f->have_pulse) {
        int32_t d = now - f->last_pulse;
        if (d >= 3 && d <= 250)
            f->pulse_q8 = (uint32_t)((int32_t)f->pulse_q8 + (d * 256 - (int32_t)f->pulse_q8) / 8);
    }
    f->last_pulse = now;
    f->have_pulse = 1;
    f->pos++;
    if (grain_density(f) && f->pos % (int)grain_every(f) == 0)
        grain(f, now);
}

uint32_t fx_bpm_x10(const fx_t *f) { return f->pulse_q8 ? 6400000u / f->pulse_q8 : 0u; }

void fx_tick(fx_t *f, int32_t now)
{
    if (grain_density(f) && (!f->have_pulse || now - f->last_pulse > 300) && now - f->next_grain >= 0) {
        f->next_grain = now + (int32_t)((grain_every(f) * f->pulse_q8) >> 8);   /* no clock: its own time */
        grain(f, now);
    }
    for (;;) {
        int i, best = -1;
        fx_pend e;
        for (i = 0; i < FX_PEND; i++)
            if (f->pend[i].used && (int32_t)(now - f->pend[i].due) >= 0 &&
                (best < 0 || (int32_t)(f->pend[i].due - f->pend[best].due) < 0))
                best = i;
        if (best < 0)
            break;
        e = f->pend[best];
        f->pend[best].used = 0;
        put(f, e.on, e.note, e.vel, e.dest, e.ch);
        if (e.kind == FXK_MAIN) {
            f->sounding[e.owner] = e.on;
            if (e.last) {
                f->stut[e.owner] = 0;
                if (!f->held[e.owner])
                    f->main_note[e.owner] = -1;
            }
        } else if (e.kind == FXK_REL) {
            f->sounding[e.owner] = 0;
            f->stut[e.owner] = 0;
            f->gated[e.owner] = 0;
            f->main_note[e.owner] = -1;
        }
    }
}

void fx_panic(fx_t *f)
{
    int i, b, n;
    for (i = 0; i < 128; i++)
        if (f->main_note[i] >= 0 || f->harm_note[i][0] >= 0 || f->harm_note[i][1] >= 0 || f->harm_note[i][2] >= 0 ||
            f->tied[i] || f->gated[i] || f->sounding[i])
            stop_note(f, i);
    fx_zero(f->pend, sizeof f->pend);
    f->grain_freeze = 0;
    f->hist_n = 0;                    /* grains wait for new notes */
    fx_zero(f->held, sizeof f->held);
    for (b = 0; b < 2; b++)                           /* anything still owed an off gets one */
        for (n = 0; n < 128; n++)
            while (f->live[b][n])
                emit1(f, 0, f->cfg.out_ch ? f->cfg.out_ch - 1 : 0, n, 0, b ? FX_DEST_LOCAL : FX_DEST_OUT);
}
