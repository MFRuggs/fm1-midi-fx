/* SPDX-License-Identifier: MPL-2.0 */
/* The MIDI effects core: notes in, processed notes out. Plain C, no platform calls, so it runs the same on the
 * FM-1 and in a test on the Mac (tests/core_test.c). The caller supplies the time (ms), the MIDI clock pulses and
 * a function that receives each note the core decides to play. */
#pragma once
#include <stdint.h>

enum { FX_DEST_OUT = 1, FX_DEST_LOCAL = 2 };          /* where a note goes: the next synth, the FM-1's own voice */
/* the first six keep their numbers (saved settings, tests); the rest were added after */
enum { FX_HARM_OFF, FX_HARM_3RD, FX_HARM_5TH, FX_HARM_6TH, FX_HARM_OCT, FX_HARM_TRIAD,
       FX_HARM_4TH, FX_HARM_7TH, FX_HARM_9TH, FX_HARM_OPEN, FX_HARM_CHORD7, FX_HARM_DRONE, FX_HARM_N };
enum { FX_DIR_UP, FX_DIR_DOWN, FX_DIR_RANDOM, FX_DIR_N };
enum { FX_SCALE_MAJOR, FX_SCALE_MINOR, FX_SCALE_DORIAN, FX_SCALE_PENT_MAJ, FX_SCALE_PENT_MIN, FX_SCALE_HARM_MIN,
       FX_SCALE_N };
enum { FX_HDEST_LOCAL, FX_HDEST_OUT, FX_HDEST_BOTH, FX_HDEST_N };
#define FX_DIV_N 4u                                   /* stutter rates: 1/8, 1/16, 1/16 triplet, 1/32 */
#define FX_GATE_N 7u                                  /* gate lengths: follow the key, 1/32, 1/16, 1/8, 1/4, 1/2, 1 bar */

/* LFOs: a bank of them, each moving one setting up and down. Their time is the sequencer's clock (a period is a
 * number of beats, up to 512), so a 120-beat LFO is the same place in its cycle every time the sequence starts. */
#define FX_LFO_N 8u
enum { FX_SHAPE_SINE, FX_SHAPE_TRI, FX_SHAPE_UP, FX_SHAPE_DOWN, FX_SHAPE_SQUARE, FX_SHAPE_SH, FX_SHAPE_SMOOTH,
       FX_SHAPE_STAIRS, FX_SHAPE_N };
enum { FX_POL_BI, FX_POL_UP, FX_POL_DOWN, FX_POL_N };
#define FX_RATE_N 15u                                 /* periods: 1/4 beat ... 512 beats (fx_rate_pulses) */
typedef struct {
    uint8_t target;       /* 0 none, else an index into fx_targets (1 ...) */
    uint8_t shape;        /* FX_SHAPE_* */
    uint8_t rate;         /* 0..FX_RATE_N-1: the period */
    uint8_t depth;        /* 0..100: how far, percent of the setting's range */
    uint8_t phase;        /* 0..99: where in its cycle it starts, percent */
    uint8_t pol;          /* FX_POL_*: swing both ways, only up from the setting, or only down */
} fx_lfo;

typedef struct {
    /* chance */
    uint8_t chance;       /* 0..100: how often a note plays at all */
    uint8_t vel_rand;     /* 0..64: random velocity, plus or minus */
    uint8_t oct_pct;      /* 0..100: how often a note jumps an octave */
    uint8_t oct_range;    /* 1..2: how far it may jump */
    /* stutter */
    uint8_t stut_pct;     /* 0..100: how often a note stutters */
    uint8_t stut_n;       /* 2..8: hits in a stutter, the first included */
    uint8_t stut_div;     /* 0..3: the rate, FX_DIV_N choices */
    uint8_t stut_decay;   /* 0..100: percent of velocity lost on each hit */
    uint8_t stut_ext;     /* 1: hits keep going after the key is let go */
    /* harmony */
    uint8_t harm_mode;    /* FX_HARM_* */
    uint8_t harm_pct;     /* 0..100: how often a note is harmonized */
    uint8_t harm_dir;     /* FX_DIR_* */
    uint8_t harm_dest;    /* FX_HDEST_* */
    /* key */
    uint8_t root;         /* 0..11: the key (C = 0) */
    uint8_t scale;        /* FX_SCALE_* */
    uint8_t out_ch;       /* 0: keep the channel the note came in on, 1..16: send on this one */
    /* more chance and dynamics */
    uint8_t protect;      /* 1: a note on the downbeat of a bar always plays */
    uint8_t fill_every;   /* 0..8: every Nth bar every note stutters (a fill); 0 off */
    uint8_t accent;       /* 0..100: how often a note is accented (louder) */
    uint8_t ghost;        /* 0..100: how often a note is a ghost note (very quiet) */
    uint8_t vel_bias;     /* 0..127 (64 = none): every velocity moved up or down by this minus 64 */
    /* more stutter */
    uint8_t climb;        /* 0..24 (12 = none): semitones each hit moves, minus 12 */
    uint8_t hit_pct;      /* 0..100: how often each repeated hit plays */
    /* pitch */
    uint8_t rt_range;     /* 0..12: random transpose, semitones plus or minus */
    uint8_t rt_pct;       /* 0..100: how often a note is transposed */
    uint8_t lock;         /* 1: every note is moved onto the scale */
    uint8_t beat_oct;     /* 0 off, 1: downbeats an octave up, 2: an octave down */
    /* time */
    uint8_t swing;        /* 0..75: percent of a 16th that off-beat 16ths are late */
    uint8_t jitter;       /* 0..40: up to this many ms of random lateness */
    uint8_t drag;         /* 0..40: every note this many ms late */
    uint8_t strum;        /* 0..80: ms between the notes of a chord */
    /* more harmony */
    uint8_t harm_vel;     /* 10..100: harmony velocity, percent of the note's */
    /* mono tricks */
    uint8_t gate_len;     /* 0..FX_GATE_N-1: 0 follows the key, else a fixed length (long ones overlap the next note) */
    uint8_t gate_rnd;     /* 0..100: random percent plus or minus on the fixed length */
    uint8_t slide_pct;    /* 0..100: how often a note is held until the next one starts (a slide) */
    /* performance */
    int8_t octave;        /* -3..3: every note sent up or down by whole octaves */
    fx_lfo lfo[FX_LFO_N];
} fx_cfg;

typedef void (*fx_emit_fn)(void *ctx, int on, int ch, int note, int vel, int dest);

#define FX_PEND 96
enum { FXK_MAIN, FXK_HARM, FXK_REL };                 /* what a waiting event is: the note's own, a harmony's, a release */
typedef struct {
    int32_t due;
    uint8_t used, on, note, vel, ch, dest, owner, last, kind;
} fx_pend;

/* what a game on the screen adds on top of the settings, never saved: charges 0..100, a knock, a height */
enum { FX_ZONE_MID, FX_ZONE_LOW, FX_ZONE_HIGH };
typedef struct {
    uint8_t stut, harm, oct, pluck, drop, zone, rat, half, grain, chaos;
} fx_game;

/* speed: repeat notes to make the line two to four times as busy, or drop them to slow it */
enum { FX_SPEED_16TH, FX_SPEED_12TH, FX_SPEED_8TH, FX_SPEED_6TH, FX_SPEED_QUARTER, FX_SPEED_THIRD, FX_SPEED_HALF, FX_SPEED_1, FX_SPEED_X2, FX_SPEED_X3, FX_SPEED_X4, FX_SPEED_N };

typedef struct {
    fx_cfg cfg;
    volatile fx_game game;
    uint8_t speed;                      /* FX_SPEED_* */
    uint8_t speed_pct;                  /* 0..100: how often a note is repeated (faster) or dropped (slower) */
    uint8_t speed_len;                  /* 10..100: each hit's length, percent of its slot */
    uint8_t speed_fade;                 /* 0..100: percent of velocity lost on each repeat */
    /* grains: tiny notes sprayed from the line's recent notes, on the clock's grid */
    uint8_t grain_density;              /* 0 off, 1..100: from one a beat to twelve */
    uint8_t grain_size;                 /* 10..200 ms */
    uint8_t grain_spray;                /* 0..15: how many notes back a grain may be picked from */
    uint8_t grain_oct;                  /* octave spread: 0 none, 1 up, 2 down, 3 both */
    uint8_t grain_freeze;               /* 1: the notes held are kept, and grains go on after the line stops */
    uint8_t mute;                       /* bypassed: no grains */
    uint8_t cha_drop, cha_stut, cha_hit, cha_wander;  /* chaos, 0..100: missing notes, rolls, hard and ghost hits, in waves */
    uint8_t chaos_wave, chaos_count;    /* this bar's strength (percent); notes counted when there is no clock */
    int32_t chaos_bar;
    uint8_t cha_knob, cha_amount;       /* a live knob, once turned (cha_knob): chaos from none to cha_amount 100 */
    uint8_t hist_note[16], hist_vel[16], hist_ch[16], hist_n, hist_w;
    int32_t next_grain;
    volatile uint8_t grain_count, grain_pitch;   /* for the screen: counts up with each grain */
    uint8_t skip;                       /* slowing: notes seen since the last one kept */
    uint8_t have_in;
    int32_t last_in;                    /* when the last note came in */
    uint32_t in_gap;                    /* ms between the last two notes: the line's step */
    fx_emit_fn emit;
    void *ctx;
    uint32_t rng;
    uint32_t pulse_q8;                  /* a MIDI clock pulse's length, ms * 256 */
    int32_t last_pulse;                 /* ms of the last pulse; valid when have_pulse */
    uint8_t have_pulse;
    int32_t pos;                        /* clock pulses since start, counted from 0 at the first one (-1: none yet) */
    int8_t main_note[128];              /* what each input note became (-1: nothing) */
    int8_t harm_note[128][3];
    int32_t start[128];                 /* when the note's first hit sounds (ms) */
    uint8_t held[128], stut[128], sounding[128], ch_in[128], tied[128], gated[128];
    uint8_t harm_dst[128];
    uint8_t live[2][128];               /* note-ons sent and not yet answered, per destination: never an off without an on */
    fx_pend pend[FX_PEND];
} fx_t;

/* the settings an LFO can move: index 0 is "none"; the rest in this table (names for the screen) */
#define FX_TARGET_N 28u
extern const char *const fx_target_name[FX_TARGET_N];
extern const char *const fx_rate_name[FX_RATE_N];
extern const char *const fx_shape_name[FX_SHAPE_N];

void fx_defaults(fx_cfg *c);
void fx_init(fx_t *f, fx_emit_fn emit, void *ctx, uint32_t seed);
void fx_note_on(fx_t *f, int32_t now, int ch, int note, int vel);
void fx_note_off(fx_t *f, int32_t now, int ch, int note);
void fx_clock(fx_t *f, int32_t now);    /* one MIDI clock pulse (24 to a quarter note) */
void fx_start(fx_t *f);                 /* MIDI start: the next clock pulse is the first of the bar */
void fx_tick(fx_t *f, int32_t now);     /* call about every ms: plays what is due */
void fx_panic(fx_t *f);                 /* every sounding note off, nothing left waiting */
uint32_t fx_bpm_x10(const fx_t *f);     /* the tempo it has measured from the clock, bpm * 10 (1200 until it hears one) */
int fx_harmonize(const fx_cfg *c, int note, int steps);   /* a note moved by scale steps (negative: down); -1 out of range */
uint32_t fx_rate_pulses(unsigned rate); /* an LFO period in clock pulses */
/* the setting at byte off of fx_cfg as the LFOs have it right now; -1 if none is moving it */
int fx_modulated(const fx_t *f, int32_t now, uint32_t off);
int fx_lfo_value(const fx_t *f, int32_t now, unsigned i);   /* LFO i right now, -1000..1000 (before its polarity and depth) */
