/* SPDX-License-Identifier: MPL-2.0 */
/* MIDI Moth: notes arrive on the TRS jack, go through the effects core (fxcore.c) and leave over USB, where the FM-1
 * plays host to the next synth. Harmony can sound on the FM-1's own voice (a small six-note one here) instead of,
 * or as well as, going out. Part of the unity build (device/unity.c, host/plat_host.c), after the platform. */
#include "fastmath.h"
#include "fxcore.c"

#define SET_MAGIC 0x4D465832u            /* "MFX2" */
typedef struct {
    uint32_t magic;
    fx_cfg cfg;
    uint8_t host_on;                     /* the USB port plays host (the synth is plugged into the FM-1) */
    uint8_t bypass;                      /* notes pass untouched */
    uint8_t rsv[2];
    uint8_t spd[4];                      /* speed, how often, length, fade (added later: older records still load) */
    uint8_t grn[4];                      /* grain density, size, spray, octaves (added later) */
    uint8_t cha[4];                      /* chaos drops, stutters, hits, wander (the last added) */
} settings_t;
static settings_t set;
static uint8_t set_dirty;
static fx_t fx;                          /* its cfg is the live one; set.cfg is what is saved */

/* ------------------------------------------------------------ local voice --- */
#define NV 6
static struct { volatile int32_t note; float phase, level, vel; } vc[NV];
static float gain_now;
static volatile uint32_t out_on, out_off, local_on_n;   /* notes sent on, sent off, played on the FM-1's voice */

static void local_on(int note, int vel)
{
    int i, pick = -1;
    for (i = 0; i < NV; i++)
        if (vc[i].note == note) { pick = i; break; }
    for (i = 0; pick < 0 && i < NV; i++)
        if (vc[i].note < 0 && vc[i].level < 0.01f) pick = i;
    for (i = 0; pick < 0 && i < NV; i++)
        if (vc[i].note < 0) pick = i;
    if (pick < 0)
        pick = 0;
    vc[pick].vel = (float)vel / 127.0f;
    vc[pick].note = note;
    local_on_n++;
}
static void local_off(int note)
{
    int i;
    for (i = 0; i < NV; i++)
        if (vc[i].note == note)
            vc[i].note = -1;
}

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i, v;
    float gain = (float)master_q12 / 4096.0f * 8300000.0f, inc[NV], target[NV];
    for (v = 0; v < NV; v++) {
        int32_t note = vc[v].note;
        target[v] = note >= 0 ? 0.12f * vc[v].vel : 0.0f;
        inc[v] = note >= 0 ? 440.0f * fm_exp2f((float)(note - 69) / 12.0f) / 44100.0f : 0.0f;
    }
    for (i = 0; i < n; i++) {
        float s = 0.0f;
        gain_now += (gain - gain_now) * 0.004f;
        for (v = 0; v < NV; v++) {
            vc[v].level += (target[v] - vc[v].level) * 0.002f;
            if (vc[v].level < 0.00002f && target[v] == 0.0f)
                continue;
            if (inc[v] > 0.0f) {
                vc[v].phase += inc[v];
                if (vc[v].phase >= 1.0f)
                    vc[v].phase -= 1.0f;
            }
            s += (4.0f * fm_fabsf(vc[v].phase - 0.5f) - 1.0f) * vc[v].level;
        }
        s *= gain_now;
        lr[2 * i] = (int32_t)s;
        lr[2 * i + 1] = (int32_t)s;
    }
}

/* ------------------------------------------------------------ MIDI path --- */
static volatile uint32_t midi_last, midi_last_port, midi_count;   /* the last message in (shown), and how many */

static void fx_out(void *ctx, int on, int ch, int note, int vel, int dest)
{
    (void)ctx;
    if (dest & FX_DEST_OUT) {
        plat_midi_send(on ? (0x09u | (0x90u | (uint32_t)ch) << 8 | (uint32_t)note << 16 | (uint32_t)vel << 24)
                          : (0x08u | (0x80u | (uint32_t)ch) << 8 | (uint32_t)note << 16),
                       TO_USB);
        if (on)
            out_on++;
        else
            out_off++;
    }
    if (dest & FX_DEST_LOCAL) {
        if (on)
            local_on(note, vel);
        else
            local_off(note);
    }
}

/* a message that is not a note goes through as it is (the channel set if the output channel is) */
static void pass(uint32_t pkt)
{
    uint32_t st = (pkt >> 8) & 0xFFu;
    if (st < 0xF0u && fx.cfg.out_ch)
        pkt = (pkt & ~(0xFu << 8)) | (uint32_t)(fx.cfg.out_ch - 1u) << 8;
    plat_midi_send(pkt, TO_USB);
}

void app_tick(void)                      /* 1 kHz, in the timer interrupt: the only reader of MIDI in */
{
    uint32_t pkt;
    int port, now = (int)plat_ms();
    while (plat_midi_in(&pkt, &port)) {
        uint32_t st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, d2 = (pkt >> 24) & 0x7Fu, ty = st & 0xF0u;
        /* from the sequencer on the jack; from USB only when no synth is plugged in (a computer, for testing) */
        if (port != PORT_TRS && !(port == PORT_USB && plat_usb_host_state() == USBH_OFF))
            continue;
        if (st == 0xFEu)                 /* active sensing */
            continue;
        if (st >= 0xF8u) {               /* clock, start, stop: the tempo for the stutters, and on to the synth */
            if (st == 0xF8u)
                fx_clock(&fx, now);
            else if (st == 0xFAu)
                fx_start(&fx);
            plat_midi_send(pkt, TO_USB);
            continue;
        }
        midi_last = pkt;
        midi_last_port = (uint32_t)port;
        midi_count++;
        if (st >= 0xF0u)
            continue;
        if (set.bypass || (ty != 0x90u && ty != 0x80u)) {
            pass(pkt);
            continue;
        }
        if (ty == 0x90u && d2)
            fx_note_on(&fx, now, (int)(st & 15u), (int)d1, (int)d2);
        else
            fx_note_off(&fx, now, (int)(st & 15u), (int)d1);
    }
    fx_tick(&fx, now);
}

static void fx_stop_all(void)            /* main loop: stop what is sounding, the tick held off meanwhile */
{
    uint32_t f = plat_lock();
    fx_panic(&fx);
    plat_unlock(f);
}

void app_panic(void)
{
    int i;
    fx_stop_all();
    for (i = 0; i < NV; i++) {
        vc[i].note = -1;
        vc[i].level = 0.0f;
    }
}

/* --------------------------------------------------------------- settings --- */
static const char *const SPEED_NAME[FX_SPEED_N] = { "1/16", "1/12", "1/8", "1/6", "QUARTER", "THIRD", "HALF", "NORMAL", "X2", "X3", "X4" };

static void speed_defaults(void)
{
    set.spd[0] = FX_SPEED_1;
    set.spd[1] = 100;
    set.spd[2] = 75;
    set.spd[3] = 0;
}

static void speed_apply(void)             /* the saved speed settings made the live ones */
{
    fx.speed = (uint8_t)clampi(set.spd[0], 0, FX_SPEED_N - 1);
    fx.speed_pct = (uint8_t)clampi(set.spd[1], 0, 100);
    fx.speed_len = (uint8_t)clampi(set.spd[2], 10, 100);
    fx.speed_fade = (uint8_t)clampi(set.spd[3], 0, 100);
}

static void grain_defaults(void)
{
    set.grn[0] = 0;
    set.grn[1] = 40;
    set.grn[2] = 4;
    set.grn[3] = 0;
}

static void grain_apply(void)
{
    fx.grain_density = (uint8_t)clampi(set.grn[0], 0, 100);
    fx.grain_size = (uint8_t)clampi(set.grn[1], 10, 200);
    fx.grain_spray = (uint8_t)clampi(set.grn[2], 0, 15);
    fx.grain_oct = (uint8_t)clampi(set.grn[3], 0, 3);
}

static void chaos_apply(void)
{
    fx.cha_drop = (uint8_t)clampi(set.cha[0], 0, 100);
    fx.cha_stut = (uint8_t)clampi(set.cha[1], 0, 100);
    fx.cha_hit = (uint8_t)clampi(set.cha[2], 0, 100);
    fx.cha_wander = (uint8_t)clampi(set.cha[3], 0, 100);
}

static settings_t undo;                  /* what a reset cleared, to bring back (until the FM-1 is switched off) */
static uint8_t have_undo;

static void settings_capture(settings_t *r)  /* the live settings, as a record (bypass is in set already) */
{
    if (r != &set)
        fx_copy(r, &set, sizeof set);
    fx_copy(&r->cfg, &fx.cfg, sizeof r->cfg);
    r->spd[0] = fx.speed;
    r->spd[1] = fx.speed_pct;
    r->spd[2] = fx.speed_len;
    r->spd[3] = fx.speed_fade;
    r->grn[0] = fx.grain_density;
    r->grn[1] = fx.grain_size;
    r->grn[2] = fx.grain_spray;
    r->grn[3] = fx.grain_oct;
    r->cha[0] = fx.cha_drop;
    r->cha[1] = fx.cha_stut;
    r->cha[2] = fx.cha_hit;
    r->cha[3] = fx.cha_wander;
}

static void settings_defaults(void)
{
    fx_zero(&set, sizeof set);
    set.magic = SET_MAGIC;
    fx_defaults(&set.cfg);
    speed_defaults();
    grain_defaults();
}

static void cfg_fix(fx_cfg *c)           /* a saved record's values back inside their ranges */
{
    uint32_t i;
    c->chance = (uint8_t)clampi(c->chance, 0, 100);
    c->vel_rand = (uint8_t)clampi(c->vel_rand, 0, 64);
    c->oct_pct = (uint8_t)clampi(c->oct_pct, 0, 100);
    c->oct_range = (uint8_t)clampi(c->oct_range, 1, 2);
    c->stut_pct = (uint8_t)clampi(c->stut_pct, 0, 100);
    c->stut_n = (uint8_t)clampi(c->stut_n, 2, 8);
    c->stut_div = (uint8_t)clampi(c->stut_div, 0, (int)FX_DIV_N - 1);
    c->stut_decay = (uint8_t)clampi(c->stut_decay, 0, 100);
    c->stut_ext = (uint8_t)(c->stut_ext != 0);
    c->harm_mode = (uint8_t)clampi(c->harm_mode, 0, FX_HARM_N - 1);
    c->harm_pct = (uint8_t)clampi(c->harm_pct, 0, 100);
    c->harm_dir = (uint8_t)clampi(c->harm_dir, 0, FX_DIR_N - 1);
    c->harm_dest = (uint8_t)clampi(c->harm_dest, 0, FX_HDEST_N - 1);
    c->root = (uint8_t)clampi(c->root, 0, 11);
    c->scale = (uint8_t)clampi(c->scale, 0, FX_SCALE_N - 1);
    c->out_ch = (uint8_t)clampi(c->out_ch, 0, 16);
    c->protect = (uint8_t)(c->protect != 0);
    c->fill_every = (uint8_t)clampi(c->fill_every, 0, 8);
    c->accent = (uint8_t)clampi(c->accent, 0, 100);
    c->ghost = (uint8_t)clampi(c->ghost, 0, 100);
    c->vel_bias = (uint8_t)clampi(c->vel_bias, 0, 127);
    c->climb = (uint8_t)clampi(c->climb, 0, 24);
    c->hit_pct = (uint8_t)clampi(c->hit_pct, 0, 100);
    c->rt_range = (uint8_t)clampi(c->rt_range, 0, 12);
    c->rt_pct = (uint8_t)clampi(c->rt_pct, 0, 100);
    c->lock = (uint8_t)(c->lock != 0);
    c->beat_oct = (uint8_t)clampi(c->beat_oct, 0, 2);
    c->swing = (uint8_t)clampi(c->swing, 0, 75);
    c->jitter = (uint8_t)clampi(c->jitter, 0, 40);
    c->drag = (uint8_t)clampi(c->drag, 0, 40);
    c->strum = (uint8_t)clampi(c->strum, 0, 80);
    c->harm_vel = (uint8_t)clampi(c->harm_vel, 10, 100);
    c->gate_len = (uint8_t)clampi(c->gate_len, 0, (int)FX_GATE_N - 1);
    c->gate_rnd = (uint8_t)clampi(c->gate_rnd, 0, 100);
    c->slide_pct = (uint8_t)clampi(c->slide_pct, 0, 100);
    if (c->octave < -3 || c->octave > 3)
        c->octave = 0;               /* settings saved when this byte was chaos (0..100) */
    for (i = 0; i < FX_LFO_N; i++) {
        c->lfo[i].target = (uint8_t)clampi(c->lfo[i].target, 0, (int)FX_TARGET_N - 1);
        c->lfo[i].shape = (uint8_t)clampi(c->lfo[i].shape, 0, (int)FX_SHAPE_N - 1);
        c->lfo[i].rate = (uint8_t)clampi(c->lfo[i].rate, 0, (int)FX_RATE_N - 1);
        c->lfo[i].depth = (uint8_t)clampi(c->lfo[i].depth, 0, 100);
        c->lfo[i].phase = (uint8_t)clampi(c->lfo[i].phase, 0, 99);
        c->lfo[i].pol = (uint8_t)clampi(c->lfo[i].pol, 0, (int)FX_POL_N - 1);
    }
}

static void settings_load(void)
{
    int n = plat_store_load(OBJ_SETTINGS, &set, sizeof set);
    {
        int full = (int)sizeof set, c = (int)sizeof set.cha, g = (int)sizeof set.grn, s = (int)sizeof set.spd;
        if (set.magic != SET_MAGIC || (n != full && n != full - c && n != full - c - g && n != full - c - g - s)) {
            settings_defaults();
        } else if (n < full) {                /* an older record: the parts it lacks, at their defaults */
            fx_zero(set.cha, sizeof set.cha);
            if (n <= full - c - g)
                grain_defaults();
            if (n <= full - c - g - s)
                speed_defaults();
            else
                set.spd[0] = (uint8_t)(set.spd[0] + FX_SPEED_QUARTER);   /* slower speeds came in below */
        }
    }
    cfg_fix(&set.cfg);
    set.host_on = 0;                     /* (no host mode: the FM-1 cannot power the synth's USB) */
    set.bypass = (uint8_t)(set.bypass != 0);
    fx_copy(&fx.cfg, &set.cfg, sizeof fx.cfg);
    speed_apply();
    grain_apply();
    chaos_apply();
    fx.mute = set.bypass;
}

void app_init(void)
{
    int i;
    for (i = 0; i < NV; i++)
        vc[i].note = -1;
    fx_init(&fx, fx_out, 0, plat_ticks24() | 1u);
    settings_load();
}

/* ------------------------------------------------------------------- UI --- */
static const char *const T_RATE[] = {"1/8", "1/16", "1/16T", "1/32"};
static const char *const T_HARM[] = {"OFF", "3RD", "5TH", "6TH", "OCTAVE", "TRIAD", "4TH", "7TH", "9TH", "OPEN", "7TH CHORD",
                                     "DRONE"};
static const char *const T_DIR[] = {"UP", "DOWN", "RANDOM"};
static const char *const T_DEST[] = {"FM-1", "OUT", "BOTH"};
static const char *const T_ROOT[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static const char *const T_SCALE[] = {"MAJOR", "MINOR", "DORIAN", "PENT MAJ", "PENT MIN", "HARM MIN"};
static const char *const T_ONOFF[] = {"OFF", "ON"};
static const char *const T_GATE[] = {"FOLLOW KEY", "1/32", "1/16", "1/8", "1/4", "1/2", "1 BAR"};
static const char *const T_BEATOCT[] = {"OFF", "UP", "DOWN"};
static const char *const T_GOCT[] = {"NONE", "UP", "DOWN", "BOTH"};
static const char *const T_POL[] = {"BOTH WAYS", "UP", "DOWN"};

typedef struct {
    const char *name;                    /* 0: no setting here */
    uint8_t *p;                          /* the setting, or 0 for a field of the LFO picked on screen */
    uint8_t lo, hi, step;
    const char *const *txt;              /* names for the values, or 0: the number, with unit */
    const char *unit;
    int8_t off;                          /* shown as the value minus this */
    uint8_t lf;                          /* for an LFO field: its place in fx_lfo, plus 1 */
} param_t;

static uint8_t lfo_sel;                  /* the LFO the LFO pages are editing, 0..FX_LFO_N-1 */
#define LF(m) ((uint8_t)(__builtin_offsetof(fx_lfo, m) + 1))

#define NPAGE 14
#define PG_CHAOS 13
#define PG_SPEED 11
#define PG_GRAIN 12
#define PG_LFO_A 9
#define PG_LFO_B 10
static const char *const PAGE_NAME[NPAGE] = {"CHANCE", "STUTTER", "HARMONY", "KEY", "TIME", "MONO", "DYNAMICS", "REPEATS",
                                             "PITCH", "LFO", "LFO MORE", "SPEED", "GRAIN", "CHAOS"};
static const param_t PARAMS[NPAGE][4] = {
    {{"PLAY", &fx.cfg.chance, 0, 100, 5, 0, "%", 0, 0}, {"VELOCITY RND", &fx.cfg.vel_rand, 0, 64, 4, 0, "", 0, 0},
     {"OCTAVE JUMP", &fx.cfg.oct_pct, 0, 100, 5, 0, "%", 0, 0}, {"JUMP RANGE", &fx.cfg.oct_range, 1, 2, 1, 0, " OCT", 0, 0}},
    {{"STUTTER", &fx.cfg.stut_pct, 0, 100, 5, 0, "%", 0, 0}, {"HITS", &fx.cfg.stut_n, 2, 8, 1, 0, "", 0, 0},
     {"RATE", &fx.cfg.stut_div, 0, FX_DIV_N - 1, 1, T_RATE, "", 0, 0}, {"FADE", &fx.cfg.stut_decay, 0, 100, 5, 0, "%", 0, 0}},
    {{"MODE", &fx.cfg.harm_mode, 0, FX_HARM_N - 1, 1, T_HARM, "", 0, 0}, {"CHANCE", &fx.cfg.harm_pct, 0, 100, 5, 0, "%", 0, 0},
     {"DIRECTION", &fx.cfg.harm_dir, 0, FX_DIR_N - 1, 1, T_DIR, "", 0, 0},
     {"SEND TO", &fx.cfg.harm_dest, 0, FX_HDEST_N - 1, 1, T_DEST, "", 0, 0}},
    {{"ROOT", &fx.cfg.root, 0, 11, 1, T_ROOT, "", 0, 0}, {"SCALE", &fx.cfg.scale, 0, FX_SCALE_N - 1, 1, T_SCALE, "", 0, 0},
     {"OUT CHANNEL", &fx.cfg.out_ch, 0, 16, 1, 0, "", 0, 0}, {"HITS RUN ON", &fx.cfg.stut_ext, 0, 1, 1, T_ONOFF, "", 0, 0}},
    {{"SWING", &fx.cfg.swing, 0, 75, 5, 0, "%", 0, 0}, {"JITTER", &fx.cfg.jitter, 0, 40, 2, 0, " MS", 0, 0},
     {"DRAG", &fx.cfg.drag, 0, 40, 2, 0, " MS", 0, 0}, {"STRUM", &fx.cfg.strum, 0, 80, 5, 0, " MS", 0, 0}},
    {{"GATE", &fx.cfg.gate_len, 0, FX_GATE_N - 1, 1, T_GATE, "", 0, 0}, {"GATE RANDOM", &fx.cfg.gate_rnd, 0, 100, 5, 0, "%", 0, 0},
     {"SLIDE", &fx.cfg.slide_pct, 0, 100, 5, 0, "%", 0, 0}, {"HARMONY LEVEL", &fx.cfg.harm_vel, 10, 100, 5, 0, "%", 0, 0}},
    {{"ACCENT", &fx.cfg.accent, 0, 100, 5, 0, "%", 0, 0}, {"GHOST NOTES", &fx.cfg.ghost, 0, 100, 5, 0, "%", 0, 0},
     {"VELOCITY", &fx.cfg.vel_bias, 0, 127, 2, 0, "", 64, 0}, {"PROTECT DOWNBEAT", &fx.cfg.protect, 0, 1, 1, T_ONOFF, "", 0, 0}},
    {{"CLIMB", &fx.cfg.climb, 0, 24, 1, 0, " SEMI", 12, 0}, {"HIT CHANCE", &fx.cfg.hit_pct, 0, 100, 5, 0, "%", 0, 0},
     {"FILL EVERY", &fx.cfg.fill_every, 0, 8, 1, 0, " BARS", 0, 0}, {0, 0, 0, 0, 0, 0, 0, 0, 0}},
    {{"TRANSPOSE", &fx.cfg.rt_range, 0, 12, 1, 0, " SEMI", 0, 0}, {"TRANSPOSE %", &fx.cfg.rt_pct, 0, 100, 5, 0, "%", 0, 0},
     {"SCALE LOCK", &fx.cfg.lock, 0, 1, 1, T_ONOFF, "", 0, 0}, {"DOWNBEAT OCTAVE", &fx.cfg.beat_oct, 0, 2, 1, T_BEATOCT, "", 0, 0}},
    {{"LFO", &lfo_sel, 0, FX_LFO_N - 1, 1, 0, "", -1, 0}, {"SHAPE", 0, 0, FX_SHAPE_N - 1, 1, fx_shape_name, "", 0, LF(shape)},
     {"LENGTH", 0, 0, FX_RATE_N - 1, 1, fx_rate_name, " BEATS", 0, LF(rate)}, {"DEPTH", 0, 0, 100, 5, 0, "%", 0, LF(depth)}},
    {{"LFO", &lfo_sel, 0, FX_LFO_N - 1, 1, 0, "", -1, 0}, {"MOVES", 0, 0, FX_TARGET_N - 1, 1, fx_target_name, "", 0, LF(target)},
     {"START AT", 0, 0, 99, 5, 0, "%", 0, LF(phase)}, {"DIRECTION", 0, 0, FX_POL_N - 1, 1, T_POL, "", 0, LF(pol)}},
    {{"SPEED", &fx.speed, 0, FX_SPEED_N - 1, 1, SPEED_NAME, "", 0, 0}, {"HOW OFTEN", &fx.speed_pct, 0, 100, 5, 0, "%", 0, 0},
     {"NOTE LENGTH", &fx.speed_len, 10, 100, 5, 0, "%", 0, 0}, {"REPEAT FADE", &fx.speed_fade, 0, 100, 5, 0, "%", 0, 0}},
    /* (CHAOS is after GRAIN) */
    {{"DENSITY", &fx.grain_density, 0, 100, 5, 0, "%", 0, 0}, {"SIZE", &fx.grain_size, 10, 200, 10, 0, " MS", 0, 0},
     {"SPRAY", &fx.grain_spray, 0, 15, 1, 0, " BACK", 0, 0}, {"OCTAVES", &fx.grain_oct, 0, 3, 1, T_GOCT, "", 0, 0}},
    {{"DROPS", &fx.cha_drop, 0, 100, 5, 0, "%", 0, 0}, {"STUTTERS", &fx.cha_stut, 0, 100, 5, 0, "%", 0, 0},
     {"HARD AND GHOST", &fx.cha_hit, 0, 100, 5, 0, "%", 0, 0}, {"WANDER", &fx.cha_wander, 0, 100, 5, 0, "%", 0, 0}},
};

static uint8_t *param_ptr(const param_t *q)
{
    return q->p ? q->p : (uint8_t *)&fx.cfg.lfo[lfo_sel] + (q->lf - 1u);
}

static struct {
    char msg[2][24];
    uint32_t msg_until;
    uint32_t btn;
    uint8_t page;
    uint8_t redraw;
    uint32_t turned_at[4];
    uint32_t lfo_draw;
} ui;

static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}

static void int_text(int32_t v, char *b)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}

static void oct_text(int32_t v, char *b)     /* -3 ... 0 ... +3 */
{
    if (v > 0)
        *b++ = '+';
    int_text(v, b);
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.redraw = 1;
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, " ");
            text_cat(t, ui.msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

static void value_text_of(const param_t *q, uint32_t v, char *t)
{
    t[0] = 0;
    if (q->txt) {
        text_cat(t, q->txt[v]);
        text_cat(t, q->unit);
    } else if (q == &PARAMS[3][2] && v == 0) {
        text_cat(t, "THRU");
    } else if (q->p == &fx.cfg.fill_every && v == 0) {
        text_cat(t, "OFF");
    } else {
        int_text((int32_t)v - q->off, t);
        text_cat(t, q->unit);
    }
}

static void value_text(const param_t *q, char *t) { value_text_of(q, *param_ptr(q), t); }

/* a setting an LFO is moving: its value right now, else -1 */
static int live_value(const param_t *q)
{
    const uint8_t *base = (const uint8_t *)&fx.cfg;
    if (!q->name || !q->p || q->p < base || q->p >= base + sizeof fx.cfg)
        return -1;
    return fx_modulated(&fx, (int32_t)plat_ms(), (uint32_t)(q->p - base));
}

static void host_apply(void) { plat_usb_host(set.host_on); }
static uint8_t game_on(void);
static void game_toggle(void);
static int master_base = -1;             /* where MASTER sat: nothing happens until it moves from there */
static int chaos_active(void);
static void game_leave(void);

static void input(void)
{
    uint32_t btn = plat_buttons(), k;
    int32_t e;
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        if (k == B_FX || k == B_SEL || k == B_ENV || k == B_LFO || k == B_EDIT || k == B_ARP || k == B_SEQ || k == B_PLAY || k == B_HOME) {
            if (k == B_LFO)                  /* the LFO button: its page, and its other page when pressed again */
                ui.page = ui.page == PG_LFO_A ? PG_LFO_B : PG_LFO_A;
            else
                ui.page = (uint8_t)(k == B_FX ? 0 : k == B_SEL ? 1 : k == B_ENV ? 2 : k == B_EDIT ? 4 : k == B_ARP ? 5 :
                                    k == B_SEQ ? 6 : k == B_HOME ? 8 : 7);       /* HOME: the pitch page */
            game_leave();
            ui.redraw = 1;
        } else if (k == B_OCTUP) {           /* OCT+: into the game and out */
            game_toggle();
            ui.redraw = 1;
        } else if (k == B_OCTDN) {           /* OCT-: the chaos page */
            ui.page = PG_CHAOS;
            game_leave();
            ui.redraw = 1;
        } else if (k == B_GLO) {             /* the speed page; pressed again: normal speed and back */
            static uint8_t was = FX_SPEED_X2;
            if (ui.page != PG_SPEED || game_on()) {
                ui.page = PG_SPEED;
                game_leave();
            } else {
                if (fx.speed != FX_SPEED_1) {
                    was = fx.speed;
                    fx.speed = FX_SPEED_1;
                } else {
                    fx.speed = was;
                }
                set_dirty = 1;
                app_say("SPEED", SPEED_NAME[fx.speed]);
            }
            ui.redraw = 1;
        } else if (k == B_SAVE) {
            settings_capture(&set);
            have_undo = 0;
            if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
                set_dirty = 0;
                app_say("SAVED", "");
            } else {
                app_say("SAVE", "FAILED");
            }
        }
    }
    if ((e = plat_enc(EN_SELECT)) != 0) {    /* SELECT: through all the pages */
        game_leave();
        ui.page = (uint8_t)(((int)ui.page + (int)e % NPAGE + NPAGE) % NPAGE);
        ui.redraw = 1;
        app_say(PAGE_NAME[ui.page], "");
    }
    if ((e = plat_enc(EN_ALGO)) != 0) {      /* ALGORITHM: the octave, from anywhere */
        char t[16];
        int32_t v = clampi((int)fx.cfg.octave + (int)e, -3, 3);
        if (v != fx.cfg.octave) {
            fx.cfg.octave = (int8_t)v;
            set_dirty = 1;
        }
        oct_text(v, t);
        app_say("OCTAVE", t);
    }
    if ((e = plat_enc(EN_PRESET)) != 0) {    /* PRESETS: the grain screen; turned there: freeze on, off */
        if (ui.page != PG_GRAIN || game_on()) {
            game_leave();
            ui.page = PG_GRAIN;
        } else {
            fx.grain_freeze = (uint8_t)(e > 0 && fx.hist_n);   /* nothing heard yet: nothing to freeze */
            app_say("GRAINS", fx.grain_freeze ? "FROZEN" : e > 0 ? "NO NOTES YET" : "LIVE");
        }
        ui.redraw = 1;
    }
    for (k = 0; k < 4u; k++) {               /* K1..K4: the page's four settings */
        const param_t *q = &PARAMS[ui.page][k];
        uint8_t *pp;
        char t[16];
        int32_t v;
        if ((e = plat_enc((int)(EN_K1 + k))) == 0 || !q->name || game_on())
            continue;
        pp = param_ptr(q);
        v = clampi((int)*pp + (int)e * q->step, q->lo, q->hi);
        if (v != *pp) {
            *pp = (uint8_t)v;
            if (q->p != &lfo_sel)
                set_dirty = 1;
        }
        ui.turned_at[k] = plat_ms();
        value_text(q, t);
        app_say(q->name, t);
    }
    if (btn != ui.btn)
        ui.redraw = 1;
    ui.btn = btn;
    plat_glow(1);
    plat_leds(btn | (set_dirty ? 1u << B_SAVE : 0u) | (set.bypass ? 1u << B_REC : 0u) | (fx.speed != FX_SPEED_1 ? 1u << B_GLO : 0u) | (game_on() ? 1u << B_OCTUP : 0u) | (chaos_active() ? 1u << B_OCTDN : 0u), 0);
}

void app_input_only(void) { input(); }

#define NIGHT RGB(6, 8, 30)
#define HILL RGB(14, 30, 48)
static void theme(uint32_t page);
#include "game.c"

static uint8_t game_on(void) { return game.on; }
static void game_leave(void) { if (game.on) game_stop(); }
/* REC: a short press is bypass. Held for 3 seconds: every setting back to the defaults, and saved so.
 * Held again, for 3 seconds, before anything is changed or saved: what was cleared comes back */
#define RESET_MS 3000u
#define TAP_MS 1000u                      /* let go sooner than this: a short press, bypass on or off */
#define UNDO_MS 3000u
static void reset_hold(void)
{
    static uint32_t since;
    static uint8_t down, done, said;
    uint32_t held, need, now = plat_ms(), f;
    uint8_t back;
    if (!(plat_buttons() & (1u << B_REC))) {
        if (down && !done && now - since < TAP_MS) {      /* bypass: everything straight through */
            fx_stop_all();
            set.bypass ^= 1u;
            fx.mute = set.bypass;
            set_dirty = 1;
            app_say("BYPASS", set.bypass ? "ON" : "OFF");
            ui.redraw = 1;
        }
        down = done = said = 0;
        return;
    }
    if (!down) {
        down = 1;
        since = now;
    }
    held = now - since;
    if (done)
        return;
    back = have_undo && !set_dirty;
    need = back ? UNDO_MS : RESET_MS;
    if (held < need) {
        uint8_t left = (uint8_t)((need - held + 999u) / 1000u);
        if (held < TAP_MS)                   /* (it may be a short press yet) */
            return;
        if (left <= 3u && left != said) {
            char t[4];
            said = left;
            int_text(left, t);
            app_say(back ? "BRING BACK IN" : "RESET IN", t);
        }
        return;
    }
    done = 1;
    game_leave();
    fx_stop_all();
    f = plat_lock();
    if (back) {
        fx_copy(&set, &undo, sizeof set);
    } else {
        settings_capture(&undo);
        settings_defaults();
    }
    have_undo = !back;
    fx_copy(&fx.cfg, &set.cfg, sizeof fx.cfg);
    speed_apply();
    grain_apply();
    chaos_apply();
    fx.mute = set.bypass;
    fx.cha_knob = 0;                       /* a reset: MASTER waits to be turned again */
    master_base = -1;
    plat_unlock(f);
    lfo_sel = 0;
    ui.page = 0;
    host_apply();
    if (plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0) {
        set_dirty = 0;
        app_say(back ? "SETTINGS" : "RESET", back ? "BACK" : "DONE");
    } else {
        set_dirty = 1;
        app_say("RESET", "NOT SAVED");
    }
}

static void game_toggle(void)
{
    if (game.on)
        game_stop();
    else
        game_start(plat_ms());
}

static void cell(int32_t x, int32_t y, int32_t w, const char *s, int on)
{
    cv_rect(x, y, w, 18, on ? C_HI : C_LINE);
    cv_text(x + (w - text_w(&FONT_XS, s)) / 2, y + 2, &FONT_XS, s, on ? C_BLACK : C_GRAY);
}

/* the grain screen: each grain a spark, newest at the right, higher notes higher; the four knobs below */
#define NSPARK 32
static struct { uint32_t at; uint8_t pitch, used; } spark[NSPARK];
static uint8_t spark_i, spark_seen;

static void grain_watch(uint32_t now)
{
    if (fx.grain_count == spark_seen)
        return;
    spark_seen = fx.grain_count;
    spark[spark_i].at = now;
    spark[spark_i].pitch = fx.grain_pitch;
    spark[spark_i].used = 1;
    spark_i = (uint8_t)((spark_i + 1u) % NSPARK);
}

/* ------------------------------------------------------------ the night --- */
/* The menus in MOTH RUN's colours: its sky, stars, moon and hills, and each page lit by a lantern of its own */
static const uint16_t PAGE_COL[NPAGE] = {
    RGB(245, 225, 150), RGB(255, 120, 60), RGB(120, 220, 120), RGB(255, 215, 80),     /* chance, stutter, harmony, key */
    RGB(80, 220, 210), RGB(90, 180, 255), RGB(220, 130, 255), RGB(255, 80, 90),       /* time, mono, dynamics, repeats */
    RGB(130, 160, 255), RGB(185, 140, 255), RGB(185, 140, 255), RGB(80, 220, 210),    /* pitch, lfo, lfo more, speed */
    RGB(200, 230, 90), RGB(255, 140, 200)};                                           /* grain, chaos */

static void theme(uint32_t page)          /* the palette's greys turned to night blues, the highlight the page's own */
{
    pal[0] = RGB(62, 58, 108);
    pal[1] = RGB(100, 96, 150);
    pal[2] = RGB(168, 166, 208);
    pal[3] = PAGE_COL[page];
    pal[4] = PAGE_COL[page];
}

static void stars(int32_t w, int32_t h, uint32_t seed, uint32_t n)   /* still ones: the pages do not scroll */
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        uint32_t r = g_hash(i + seed);
        cv_rect((int32_t)(r % (uint32_t)w), (int32_t)((r >> 9) % (uint32_t)h), 1 + (int32_t)((r >> 20) & 1u),
                1 + (int32_t)((r >> 20) & 1u), (r >> 22) & 1u ? RGB(150, 150, 200) : RGB(90, 90, 140));
    }
}

static void grain_draw(uint32_t now)
{
    char t[24];
    uint32_t i;
    cv_rect(4, 22, 232, 74, C_LINE);
    cv_rect(5, 23, 230, 72, NIGHT);
    stars(228, 68, 41u, 14u);
    for (i = 0; i < NSPARK; i++) {
        uint32_t age = now - spark[i].at;
        int32_t x, y, z;
        if (!spark[i].used || age >= 1600u)
            continue;
        x = 224 - (int32_t)(age * 214u / 1600u);
        y = 85 - clampi((int)spark[i].pitch - 36, 0, 60);
        z = 3 + (int32_t)fx.grain_size / 30;
        if (age > 800u)
            z = z / 2 + 1;
        cv_rect(x, y, z, z, age < 150u ? C_WHITE : age < 800u ? C_HI : C_DIM);
    }
    if (fx.grain_freeze)
        cv_text(10, 26, &FONT_XS, "FROZEN", C_HI);
    else if (!fx.grain_density)
        cv_text(10, 26, &FONT_XS, "TURN K1 TO START", C_GRAY);
    for (i = 0; i < 4u; i++) {
        const param_t *q = &PARAMS[PG_GRAIN][i];
        int32_t x = i & 1u ? 124 : 4, y = i < 2u ? 100 : 122;
        int32_t w = ((int32_t)*param_ptr(q) - q->lo) * 112 / (q->hi - q->lo);
        int lit = ui.turned_at[i] && now - ui.turned_at[i] < 300u;
        value_text(q, t);
        cv_text(x, y, &FONT_XS, q->name, lit ? C_HI : C_GRAY);
        cv_text(x + 112 - text_w(&FONT_XS, t), y, &FONT_XS, t, lit ? C_HI : C_WHITE);
        cv_rect(x, y + 16, 112, 3, C_LINE);
        cv_rect(x, y + 16, w < 1 ? 1 : w, 3, C_HI);
    }
}

static void draw(void)
{
    char t[24];
    uint32_t i, now = plat_ms();
    theme(ui.page);
    cv_begin(240, 32, NIGHT);                 /* the header: the name, or a message for a moment */
    stars(240, 30, 3u, 16u);
    if (now < ui.msg_until) {
        int32_t x = cv_text(10, 6, &FONT_B, ui.msg[0], C_WHITE);
        cv_text(x + 8, 6, &FONT_B, ui.msg[1], C_HI);
    } else {
        cv_text(10, 6, &FONT_B, APP_NAME, C_WHITE);
        if (set.bypass) {
            cv_text(230 - text_w(&FONT_B, "BYPASS"), 6, &FONT_B, "BYPASS", C_HI);
        } else {                              /* the game's moon */
            g_disc(218, 16, 11, RGB(60, 60, 90));
            g_disc(218, 16, 8, RGB(245, 240, 205));
            g_disc(222, 13, 6, RGB(60, 60, 90));
        }
    }
    cv_blit(0, 0);
    cv_begin(240, 144, NIGHT);                /* the pages, and the page's four settings */
    for (i = 0; i < 8u; i++)                  /* the sky, lighter toward the ground */
        cv_rect(0, (int32_t)i * 18, 240, 18, RGB(6 + (int)i * 3, 8 + (int)i, 30 + (int)i * 6));
    stars(240, 144, 7u, 30u);
    cv_rect(4, 0, 232, 18, C_HI);              /* the page: its name, and where it is among them */
    cv_text(10, 2, &FONT_XS, PAGE_NAME[ui.page], C_BLACK);
    for (i = 0; i < NPAGE; i++)
        cv_rect(236 - (int32_t)(NPAGE - i) * 9, 6, 6, 6, i == ui.page ? C_BLACK : C_DIM);
    if (ui.page == PG_GRAIN)
        grain_draw(now);
    for (i = 0; i < 4u && ui.page != PG_GRAIN; i++) {
        const param_t *q = &PARAMS[ui.page][i];
        int32_t y = 26 + (int32_t)i * 29, w;
        int lit = ui.turned_at[i] && now - ui.turned_at[i] < 300u;
        if (!q->name)
            continue;
        w = ((int32_t)*param_ptr(q) - q->lo) * 224 / (q->hi - q->lo);
        value_text(q, t);
        cv_text(8, y, &FONT_XS, q->name, lit ? C_HI : C_GRAY);
        cv_text(232 - text_w(&FONT_B, t), y - 2, &FONT_B, t, lit ? C_HI : C_WHITE);
        cv_rect(8, y + 17, 224, 3, C_LINE);
        cv_rect(8, y + 17, w < 1 ? 1 : w, 3, C_HI);
        g_disc(8 + w, y + 18, lit ? 5 : 3, C_HI);             /* a little lantern at the value */
        {
            int live = live_value(q);
            if (live >= 0) {                  /* an LFO has it: where it is now, a white lantern that moves */
                char s[24];
                int32_t at = (live - q->lo) * 224 / (q->hi - q->lo);
                cv_rect(8 + (at < w ? at : w), y + 21, at < w ? w - at : at - w, 2, C_WHITE);
                g_disc(8 + at, y + 18, 5, C_WHITE);
                s[0] = '~';
                value_text_of(q, (uint32_t)live, s + 1);
                cv_text(224 - text_w(&FONT_B, t) - text_w(&FONT_XS, s), y, &FONT_XS, s, C_WHITE);
            }
        }
    }
    cv_blit(0, 36);
    cv_begin(240, 60, HILL);                  /* the connections: the synth on USB, the tempo, what came in */
    for (i = 0; i < 240u; i += 8u) {          /* grass along the hill's top */
        cv_line((int32_t)i, 3, (int32_t)i + 2, 0, RGB(50, 110, 80));
        cv_line((int32_t)i + 3, 3, (int32_t)i + 2, 1, RGB(70, 140, 90));
    }
    {
        int32_t x;
        cv_text(4, 2, &FONT_XS, "SPEED", C_GRAY);
        cv_text(50, 2, &FONT_XS, SPEED_NAME[fx.speed], fx.speed != FX_SPEED_1 ? C_HI : C_DIM);
        int_text((int32_t)(fx_bpm_x10(&fx) / 10u), t);
        text_cat(t, ".");
        {
            char d[4];
            int_text((int32_t)(fx_bpm_x10(&fx) % 10u), d);
            text_cat(t, d);
        }
        x = cv_text(160, 2, &FONT_XS, "BPM", C_GRAY);
        cv_text(x + 6, 2, &FONT_XS, t, C_WHITE);
    }
    int_text((int32_t)out_on, t);
    cv_text(4, 18, &FONT_XS, "SENT", C_GRAY);
    cv_text(36, 18, &FONT_XS, t, C_WHITE);
    if (fx.cha_knob) {                        /* MASTER, once turned */
        int_text((int32_t)fx.cha_amount, t);
        text_cat(t, "%");
        cv_text(100, 18, &FONT_XS, "CHAOS", C_GRAY);
        cv_text(150, 18, &FONT_XS, t, fx.cha_amount ? C_HI : C_WHITE);
    } else if (chaos_active()) {
        cv_text(100, 18, &FONT_XS, "CHAOS ON", C_HI);
    }
    if (midi_count) {
        static const char *const PORT[NPORTS] = {"USB", "BLE", "TRS"};
        static const char HEX[] = "0123456789ABCDEF";
        uint32_t m = midi_last, b;
        char h[12];
        for (b = 0; b < 3u; b++) {
            uint32_t v = (m >> (8u + 8u * b)) & 0xFFu;
            h[3 * b] = HEX[v >> 4];
            h[3 * b + 1] = HEX[v & 15u];
            h[3 * b + 2] = b < 2u ? ' ' : 0;
        }
        cv_text(4, 34, &FONT_XS, "IN", C_GRAY);
        cv_text(22, 34, &FONT_XS, midi_last_port < NPORTS ? PORT[midi_last_port] : "", C_HI);
        cv_text(52, 34, &FONT_XS, h, C_WHITE);
    }
    cv_text(150, 34, &FONT_XS, "OCT", C_GRAY);
    oct_text(fx.cfg.octave, t);
    cv_text(190, 34, &FONT_XS, t, fx.cfg.octave ? C_HI : C_WHITE);
    if (ui.page == PG_LFO_A || ui.page == PG_LFO_B) {   /* the LFO being edited, where it is right now */
        int32_t v = fx_lfo_value(&fx, (int32_t)now, lfo_sel);
        cv_rect(4, 50, 232, 3, C_LINE);
        cv_rect(4 + (v + 1000) * 228 / 2000, 48, 4, 8, C_HI);
    }
    cv_blit(0, 180);
}

void app_ui_init(void)
{
    lcd_fill(0, 0, 240, 240, NIGHT);
    host_apply();
    ui.redraw = 1;
}

static int chaos_active(void)
{
    return fx.cha_knob ? fx.cha_amount > 0 : (fx.cha_drop | fx.cha_stut | fx.cha_hit) != 0;
}

static void master_poll(void)             /* MASTER: how strong the chaos is (dead travel at both ends) */
{
    char t[8];
    int a = clampi(((int)plat_master() - 100) * 100 / 3900, 0, 100), d;
    if (master_base < 0)
        master_base = a;
    if (!fx.cha_knob) {
        if (a - master_base < 3 && master_base - a < 3)
            return;
        fx.cha_knob = 1;
    } else {
        d = a - (int)fx.cha_amount;
        if (!d || (d > -2 && d < 2 && a != 0 && a != 100))     /* (the pot's noise) */
            return;
    }
    fx.cha_amount = (uint8_t)a;
    int_text(a, t);
    text_cat(t, "%");
    app_say("CHAOS", t);
    ui.redraw = 1;
}

void app_frame(void)
{
    static uint32_t last_midi, last_out, last_state;
    uint32_t now = plat_ms(), state = (uint32_t)plat_usb_host_state();
    input();
    master_poll();
    reset_hold();
    ann_tick(now);
    if (plat_usb_lost())                     /* a synth unplugged: let go of what it was holding */
        fx_stop_all();
    if (plat_usb_host_msg() != USBH_MSG_NONE || state != last_state) {
        last_state = state;
        ui.redraw = 1;
    }
    if (midi_count != last_midi || out_on != last_out) {
        last_midi = midi_count;
        last_out = out_on;
        ui.redraw = 1;
    }
    if ((ui.page == PG_LFO_A || ui.page == PG_LFO_B) && now - ui.lfo_draw >= 100u) {
        ui.lfo_draw = now;
        ui.redraw = 1;
    }
    if (ui.page != PG_GRAIN && now - ui.lfo_draw >= 60u) {     /* a setting on show that an LFO moves */
        uint32_t i;
        for (i = 0; i < 4u; i++)
            if (live_value(&PARAMS[ui.page][i]) >= 0) {
                ui.lfo_draw = now;
                ui.redraw = 1;
                break;
            }
    }
    grain_watch(now);
    if (ui.page == PG_GRAIN && now - ui.lfo_draw >= 40u) {
        ui.lfo_draw = now;
        ui.redraw = 1;
    }
    if (ui.msg_until && now >= ui.msg_until) {
        ui.msg_until = 0;
        ui.redraw = 1;
    }
    if (game.on) {                           /* the game moves and redraws about 30 times a second */
        if (now - game.last >= 33u) {
            game_step(now);
            game_draw(now);
        }
        ui.redraw = 0;
    } else if (ui.redraw) {
        ui.redraw = 0;
        draw();
    }
}

/* ------------------------------------------------------------ companion --- */
int app_file_busy(void) { return 0; }
void app_file_changed(uint32_t obj)
{
    if (obj != OBJ_SETTINGS)
        return;
    settings_load();
    set_dirty = 0;
    ui.redraw = 1;
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "page"))
        *got = ui.page;
    else if (!strcmp(what, "bypass"))
        *got = set.bypass;
    else if (!strcmp(what, "freeze"))
        *got = fx.grain_freeze;
    else if (!strcmp(what, "amount"))
        *got = fx.cha_knob ? fx.cha_amount : -1;
    else if (!strcmp(what, "chaos"))
        *got = fx.cha_drop;
    else if (!strcmp(what, "speed"))
        *got = fx.speed;
    else if (!strcmp(what, "host"))
        *got = set.host_on;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "out_on"))
        *got = (int)out_on;
    else if (!strcmp(what, "out_off"))
        *got = (int)out_off;
    else if (!strcmp(what, "local_on"))
        *got = (int)local_on_n;
    else if (!strcmp(what, "chance"))
        *got = fx.cfg.chance;
    else if (!strcmp(what, "stut_pct"))
        *got = fx.cfg.stut_pct;
    else if (!strcmp(what, "harm_mode"))
        *got = fx.cfg.harm_mode;
    else if (!strcmp(what, "octave"))
        *got = fx.cfg.octave;
    else if (!strcmp(what, "lfo_sel"))
        *got = lfo_sel;
    else if (!strcmp(what, "lfo_target"))
        *got = fx.cfg.lfo[lfo_sel].target;
    else if (!strcmp(what, "lfo_rate"))
        *got = fx.cfg.lfo[lfo_sel].rate;
    else if (!strcmp(what, "swing"))
        *got = fx.cfg.swing;
    else if (!strcmp(what, "game"))
        *got = game.on;
    else if (!strcmp(what, "moth_y"))
        *got = game.y >> 8;
    else if (!strcmp(what, "zone"))
        *got = fx.game.zone;
    else if (!strcmp(what, "bpm10"))
        *got = (int)fx_bpm_x10(&fx);
    else
        return 0;
    return 1;
}
#endif
