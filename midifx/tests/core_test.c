/* SPDX-License-Identifier: MPL-2.0 */
/* The effects core on the host: cc -Wall -Wextra -o core_test tests/core_test.c fxcore.c && ./core_test */
#include <stdio.h>
#include <string.h>
#include "../fxcore.h"

static struct { int32_t t; int on, ch, note, vel, dest; } log_[400000];
static int nlog;
static int32_t clk;
static void emit(void *ctx, int on, int ch, int note, int vel, int dest)
{
    (void)ctx;
    if (nlog < 400000) {
        log_[nlog].t = clk; log_[nlog].on = on; log_[nlog].ch = ch;
        log_[nlog].note = note; log_[nlog].vel = vel; log_[nlog].dest = dest;
        nlog++;
    }
}
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static int count(int on, int dest)
{
    int i, n = 0;
    for (i = 0; i < nlog; i++)
        if (log_[i].on == on && (log_[i].dest & dest))
            n++;
    return n;
}
static void run(fx_t *f, int32_t until) { for (; clk <= until; clk++) fx_tick(f, clk); }
static void fresh(fx_t *f, uint32_t seed) { fx_init(f, emit, 0, seed); nlog = 0; clk = 0; }

int main(void)
{
    fx_t f;
    int i, ons, pairs_ok;

    /* a plain note passes through with its channel */
    fresh(&f, 1);
    fx_note_on(&f, clk, 2, 60, 100);
    CHECK(nlog == 1 && log_[0].on && log_[0].note == 60 && log_[0].vel == 100 && log_[0].ch == 2);
    fx_note_off(&f, clk, 2, 60);
    CHECK(nlog == 2 && !log_[1].on && log_[1].note == 60);

    /* output channel override */
    fresh(&f, 1);
    f.cfg.out_ch = 5;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(log_[0].ch == 4);

    /* chance 0 plays nothing, and its note-off is silent */
    fresh(&f, 1);
    f.cfg.chance = 0;
    fx_note_on(&f, clk, 0, 60, 100);
    fx_note_off(&f, clk, 0, 60);
    CHECK(nlog == 0);

    /* chance 50 over many notes: about half */
    fresh(&f, 7);
    f.cfg.chance = 50;
    for (i = 0; i < 2000; i++) {
        fx_note_on(&f, clk, 0, 60, 100);
        fx_note_off(&f, clk, 0, 60);
    }
    ons = count(1, 255);
    CHECK(ons > 850 && ons < 1150);
    CHECK(count(1, 255) == count(0, 255));           /* every note-on has its note-off */

    /* stutter, hits keep going past the key (ext): 4 on, 4 off, 125 ms apart at 120 bpm */
    fresh(&f, 3);
    f.cfg.stut_pct = 100; f.cfg.stut_n = 4; f.cfg.stut_div = 1; f.cfg.stut_ext = 1; f.cfg.stut_decay = 20;
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, 10);
    fx_note_off(&f, clk, 0, 60);
    run(&f, 600);
    CHECK(count(1, 255) == 4 && count(0, 255) == 4);
    {
        int idx[4], k = 0;
        for (i = 0; i < nlog; i++) if (log_[i].on) idx[k++] = i;
        CHECK(k == 4);
        CHECK(log_[idx[1]].t - log_[idx[0]].t >= 124 && log_[idx[1]].t - log_[idx[0]].t <= 126);
        CHECK(log_[idx[1]].vel == 80 && log_[idx[2]].vel == 64 && log_[idx[3]].vel == 51);   /* 20% down each hit */
    }

    /* stutter cut by the key (ext off): the hits stop with the note-off, and it is silent after */
    fresh(&f, 3);
    f.cfg.stut_pct = 100; f.cfg.stut_n = 4; f.cfg.stut_ext = 0;
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, 140);
    fx_note_off(&f, clk, 0, 60);
    ons = count(1, 255);
    run(&f, 1000);
    CHECK(ons == 2 && count(1, 255) == 2 && count(1, 255) == count(0, 255));

    /* a stutter retriggered before it ends does not leave hits of the old one behind */
    fresh(&f, 3);
    f.cfg.stut_pct = 100; f.cfg.stut_n = 8; f.cfg.stut_ext = 1;
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, 50);
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, 3000);
    CHECK(count(1, 255) == 1 + 8 && count(1, 255) == count(0, 255));

    /* tempo from the clock: 20 ms pulses are 125 bpm, and a stutter follows it (6 pulses = 120 ms) */
    fresh(&f, 3);
    for (i = 0; i < 80; i++) { clk = i * 20; fx_clock(&f, clk); }
    CHECK(fx_bpm_x10(&f) > 1240 && fx_bpm_x10(&f) < 1260);

    /* harmony: C major, a third up and down, out-of-scale notes snap down first */
    fresh(&f, 1);
    f.cfg.root = 0; f.cfg.scale = FX_SCALE_MAJOR;
    CHECK(fx_harmonize(&f.cfg, 60, 2) == 64);
    CHECK(fx_harmonize(&f.cfg, 64, 2) == 67);
    CHECK(fx_harmonize(&f.cfg, 71, 2) == 74);
    CHECK(fx_harmonize(&f.cfg, 60, -2) == 57);
    CHECK(fx_harmonize(&f.cfg, 61, 2) == 64);
    CHECK(fx_harmonize(&f.cfg, 60, 7) == 72);
    CHECK(fx_harmonize(&f.cfg, 126, 4) == -1);
    f.cfg.root = 9; f.cfg.scale = FX_SCALE_PENT_MIN;   /* A minor pentatonic: A C D E G */
    CHECK(fx_harmonize(&f.cfg, 57, 2) == 62);

    /* a triad sent to the local voice, held with the note and let go with it */
    fresh(&f, 1);
    f.cfg.harm_mode = FX_HARM_TRIAD; f.cfg.harm_dest = FX_HDEST_LOCAL;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(nlog == 3 && log_[1].note == 64 && log_[2].note == 67 && log_[1].dest == FX_DEST_LOCAL);
    CHECK(log_[0].dest == FX_DEST_OUT);
    fx_note_off(&f, clk, 0, 60);
    CHECK(nlog == 6 && count(0, FX_DEST_LOCAL) == 2 && count(0, FX_DEST_OUT) == 1);

    /* everything at once, many notes: every note-on is answered by a note-off, none left sounding */
    fresh(&f, 99);
    f.cfg.chance = 70; f.cfg.oct_pct = 50; f.cfg.oct_range = 2; f.cfg.vel_rand = 30;
    f.cfg.stut_pct = 50; f.cfg.stut_n = 5; f.cfg.harm_mode = FX_HARM_TRIAD; f.cfg.harm_dir = FX_DIR_RANDOM;
    f.cfg.harm_dest = FX_HDEST_BOTH;
    for (i = 0; i < 400; i++) {
        int n = 36 + (i * 7) % 60;
        fx_note_on(&f, clk, 0, n, 90);
        run(&f, clk + 30);
        fx_note_off(&f, clk, 0, n);
        run(&f, clk + 60);
    }
    run(&f, clk + 2000);
    pairs_ok = count(1, 255) == count(0, 255);
    CHECK(pairs_ok);
    for (i = 0; i < nlog; i++) CHECK(log_[i].note >= 0 && log_[i].note <= 127 && log_[i].vel >= 0 && log_[i].vel <= 127);

    /* panic */
    fresh(&f, 1);
    f.cfg.stut_pct = 100; f.cfg.harm_mode = FX_HARM_5TH;
    fx_note_on(&f, clk, 0, 60, 100);
    fx_panic(&f);
    run(&f, 1000);
    CHECK(count(1, 255) == 2 && count(1, 255) == count(0, 255));

    /* ---- LFOs ---- */
    CHECK(fx_rate_pulses(7) == 768 && fx_rate_pulses(8) == 1536 && fx_rate_pulses(10) == 2880 && fx_rate_pulses(14) == 12288);
    {   /* a 120-beat ramp: rises across 2880 clock pulses, then starts over */
        fx_t g;
        fresh(&g, 1);
        g.have_pulse = 1;
        g.cfg.lfo[0].shape = FX_SHAPE_UP; g.cfg.lfo[0].rate = 10; g.cfg.lfo[0].depth = 100;
        g.pos = 0;    CHECK(fx_lfo_value(&g, 0, 0) == -1000);
        g.pos = 1440; CHECK(fx_lfo_value(&g, 0, 0) > -5 && fx_lfo_value(&g, 0, 0) < 5);
        g.pos = 2879; CHECK(fx_lfo_value(&g, 0, 0) > 990);
        g.pos = 2880; CHECK(fx_lfo_value(&g, 0, 0) == -1000);
        g.pos = 2880 * 5 + 720; CHECK(fx_lfo_value(&g, 0, 0) > -505 && fx_lfo_value(&g, 0, 0) < -495);
        g.cfg.lfo[0].phase = 50;                         /* starting half way through */
        g.pos = 0; CHECK(fx_lfo_value(&g, 0, 0) > -5 && fx_lfo_value(&g, 0, 0) < 5);
    }
    {   /* every shape stays in range at every phase, and sample-and-hold keeps one value through a cycle */
        fx_t g;
        unsigned s, r;
        int p, bad = 0, a, b;
        fresh(&g, 1);
        g.have_pulse = 1;
        for (s = 0; s < FX_SHAPE_N; s++)
            for (r = 0; r < FX_RATE_N; r++) {
                g.cfg.lfo[0].shape = (uint8_t)s; g.cfg.lfo[0].rate = (uint8_t)r;
                for (p = 0; p < 40000; p += 37) {
                    int v;
                    g.pos = p; v = fx_lfo_value(&g, 0, 0);
                    if (v < -1000 || v > 1000) bad++;
                }
            }
        CHECK(!bad);
        g.cfg.lfo[0].shape = FX_SHAPE_SH; g.cfg.lfo[0].rate = 5;
        g.pos = 10; a = fx_lfo_value(&g, 0, 0); g.pos = 180; b = fx_lfo_value(&g, 0, 0);
        CHECK(a == b);
        g.pos = 200; b = fx_lfo_value(&g, 0, 0);
        CHECK(a != b);
    }
    {   /* an LFO on the play chance: near 0 at the start of a 120-beat ramp, near 100 at its end */
        fx_t g;
        int lo, hi;
        fresh(&g, 5);
        g.have_pulse = 1;
        g.cfg.chance = 0;
        g.cfg.lfo[0].target = 1; g.cfg.lfo[0].shape = FX_SHAPE_UP; g.cfg.lfo[0].rate = 10;
        g.cfg.lfo[0].depth = 100; g.cfg.lfo[0].pol = FX_POL_UP;
        g.pos = 0;
        for (i = 0; i < 200; i++) { fx_note_on(&g, clk, 0, 60, 90); fx_note_off(&g, clk, 0, 60); }
        lo = count(1, 255);
        g.pos = 2879;
        for (i = 0; i < 200; i++) { fx_note_on(&g, clk, 0, 60, 90); fx_note_off(&g, clk, 0, 60); }
        hi = count(1, 255) - lo;
        CHECK(lo == 0 && hi > 170);
    }

    /* ---- time ---- */
    fresh(&f, 1);                                        /* swing: the second 16th of an eighth is late */
    f.have_pulse = 1; f.cfg.swing = 50;
    f.pos = 0; fx_note_on(&f, clk, 0, 60, 100);
    CHECK(nlog == 1);
    f.pos = 6; fx_note_on(&f, clk, 0, 62, 100);
    CHECK(nlog == 1);
    run(&f, 61); CHECK(nlog == 1);
    run(&f, 63); CHECK(nlog == 2 && log_[1].t >= 61 && log_[1].t <= 63);
    fresh(&f, 1);                                        /* jitter: late by up to its amount, never early */
    f.cfg.jitter = 20;
    for (i = 0; i < 200; i++) { fx_note_on(&f, clk, 0, 60, 100); fx_note_off(&f, clk, 0, 60); run(&f, clk + 25); }
    CHECK(count(1, 255) == 200 && count(1, 255) == count(0, 255));
    fresh(&f, 1);                                        /* drag: every note 30 ms late, and a short key still plays */
    f.cfg.drag = 30;
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, 5); fx_note_off(&f, clk, 0, 60);
    run(&f, 200);
    CHECK(count(1, 255) == 1 && count(0, 255) == 1 && log_[0].t == 30 && log_[1].t > log_[0].t);

    /* ---- mono tricks ---- */
    fresh(&f, 1);                                        /* a fixed gate (1/8 = 250 ms) ignores the key */
    f.cfg.gate_len = 3;
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, 10); fx_note_off(&f, clk, 0, 60);
    run(&f, 600);
    CHECK(count(1, 255) == 1 && count(0, 255) == 1 && log_[1].t >= 249 && log_[1].t <= 251);
    fresh(&f, 1);                                        /* a long gate overlaps the next note */
    f.cfg.gate_len = 6;
    fx_note_on(&f, clk, 0, 60, 100); run(&f, 10); fx_note_off(&f, clk, 0, 60);
    run(&f, 125); fx_note_on(&f, clk, 0, 62, 100); fx_note_off(&f, clk, 0, 62);
    CHECK(count(0, 255) == 0);
    run(&f, 5000);
    CHECK(count(1, 255) == 2 && count(0, 255) == 2);
    fresh(&f, 1);                                        /* a slide: the old note ends just after the new one starts */
    f.cfg.slide_pct = 100;
    fx_note_on(&f, clk, 0, 60, 100); run(&f, 100); fx_note_off(&f, clk, 0, 60);
    CHECK(nlog == 1);
    run(&f, 200); fx_note_on(&f, clk, 0, 62, 100);
    CHECK(nlog == 2 && log_[1].on && log_[1].note == 62);
    run(&f, 230);
    CHECK(nlog == 3 && !log_[2].on && log_[2].note == 60 && log_[2].t - log_[1].t >= 11 && log_[2].t - log_[1].t <= 13);
    fx_note_off(&f, clk, 0, 62);                          /* the last one is held (it would slide into the next) ... */
    CHECK(count(0, 255) == 1);
    fx_panic(&f);                                         /* ... until panic lets it go */
    CHECK(count(0, 255) == 2);

    /* ---- pitch ---- */
    fresh(&f, 1);
    f.cfg.lock = 1; f.cfg.root = 0; f.cfg.scale = FX_SCALE_MAJOR;
    fx_note_on(&f, clk, 0, 61, 100);
    CHECK(log_[0].note == 60);
    fresh(&f, 1);                                        /* random transpose stays within its range */
    f.cfg.rt_range = 5; f.cfg.rt_pct = 100;
    for (i = 0; i < 300; i++) { fx_note_on(&f, clk, 0, 60, 100); fx_note_off(&f, clk, 0, 60); }
    {
        int lo = 127, hi = 0;
        for (i = 0; i < nlog; i++) if (log_[i].on) { if (log_[i].note < lo) lo = log_[i].note; if (log_[i].note > hi) hi = log_[i].note; }
        CHECK(lo >= 55 && hi <= 65 && lo <= 56 && hi >= 64);
    }
    fresh(&f, 1);                                        /* downbeat octave */
    f.have_pulse = 1; f.cfg.beat_oct = 1;
    f.pos = 0; fx_note_on(&f, clk, 0, 60, 100); f.pos = 12; fx_note_on(&f, clk, 0, 62, 100);
    CHECK(log_[0].note == 72 && log_[1].note == 62);

    /* ---- chance and dynamics ---- */
    fresh(&f, 1);                                        /* protected downbeat plays even at chance 0 */
    f.have_pulse = 1; f.cfg.chance = 0; f.cfg.protect = 1;
    f.pos = 0; fx_note_on(&f, clk, 0, 60, 100); f.pos = 12; fx_note_on(&f, clk, 0, 62, 100);
    CHECK(nlog == 1 && log_[0].note == 60);
    fresh(&f, 1);                                        /* a fill every 2nd bar: stutter on bar 2 only */
    f.have_pulse = 1; f.cfg.fill_every = 2; f.cfg.stut_n = 4;
    f.pos = 0; fx_note_on(&f, clk, 0, 60, 100); run(&f, 2000); fx_note_off(&f, clk, 0, 60);
    CHECK(count(1, 255) == 1);
    f.pos = 96; fx_note_on(&f, clk, 0, 60, 100); run(&f, clk + 2000);
    CHECK(count(1, 255) == 1 + 4);
    fresh(&f, 1);                                        /* velocity: bias and accent */
    f.cfg.vel_bias = 74;
    fx_note_on(&f, clk, 0, 60, 80);
    CHECK(log_[0].vel == 90);
    fresh(&f, 1);
    f.cfg.accent = 100;
    fx_note_on(&f, clk, 0, 60, 80);
    CHECK(log_[0].vel == 115);
    fresh(&f, 1);
    f.cfg.ghost = 100;
    fx_note_on(&f, clk, 0, 60, 80);
    CHECK(log_[0].vel < 40);
    fresh(&f, 3);                                        /* octave: every note and its harmony move, and are let go */
    f.cfg.octave = -3; f.cfg.harm_mode = FX_HARM_CHORD7; f.cfg.harm_dest = FX_HDEST_OUT;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(nlog == 4 && log_[0].note == 24 && log_[1].note == 28 && log_[3].note == 35);
    f.cfg.octave = 2;                                    /* turned while held: the offs still match */
    fx_note_off(&f, clk, 0, 60);
    CHECK(count(0, 255) == 4 && log_[4].note < 36);
    fresh(&f, 3);                                        /* off the top of the range: comes back by octaves */
    f.cfg.octave = 3;
    fx_note_on(&f, clk, 0, 120, 100);
    CHECK(nlog == 1 && log_[0].note == 120);

    /* ---- more stutter ---- */
    fresh(&f, 1);                                        /* climb: each hit two semitones up */
    f.cfg.stut_pct = 100; f.cfg.stut_n = 4; f.cfg.climb = 14;
    fx_note_on(&f, clk, 0, 60, 100); run(&f, 1000);
    {
        int k = 0, want[4] = {60, 62, 64, 66};
        for (i = 0; i < nlog; i++) if (log_[i].on) { CHECK(k < 4 && log_[i].note == want[k]); k++; }
        CHECK(k == 4 && count(0, 255) == 4);
    }
    fresh(&f, 1);                                        /* hit chance 0: only the first hit */
    f.cfg.stut_pct = 100; f.cfg.stut_n = 6; f.cfg.hit_pct = 0;
    fx_note_on(&f, clk, 0, 60, 100); run(&f, 1000); fx_note_off(&f, clk, 0, 60);
    CHECK(count(1, 255) == 1 && count(0, 255) == 1);

    /* ---- more harmony ---- */
    fresh(&f, 1);                                        /* a seventh chord: E G B above C */
    f.cfg.harm_mode = FX_HARM_CHORD7; f.cfg.harm_dest = FX_HDEST_OUT;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(nlog == 4 && log_[1].note == 64 && log_[2].note == 67 && log_[3].note == 71);
    fresh(&f, 1);                                        /* open voicing: a fifth and a tenth */
    f.cfg.harm_mode = FX_HARM_OPEN; f.cfg.harm_dest = FX_HDEST_OUT;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(nlog == 3 && log_[1].note == 67 && log_[2].note == 76);
    fresh(&f, 1);                                        /* strum: the chord notes a step apart */
    f.cfg.harm_mode = FX_HARM_TRIAD; f.cfg.harm_dest = FX_HDEST_OUT; f.cfg.strum = 20;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(nlog == 1);
    run(&f, 45);
    CHECK(nlog == 3 && log_[1].t >= 19 && log_[1].t <= 21 && log_[2].t >= 39 && log_[2].t <= 41);
    fx_note_off(&f, clk, 0, 60);
    CHECK(count(0, 255) == 3);
    fresh(&f, 1);                                        /* a very short key does not strand a strummed note */
    f.cfg.harm_mode = FX_HARM_TRIAD; f.cfg.harm_dest = FX_HDEST_OUT; f.cfg.strum = 20;
    fx_note_on(&f, clk, 0, 60, 100); run(&f, 3); fx_note_off(&f, clk, 0, 60);
    run(&f, 500);
    CHECK(count(1, 255) == 3 && count(0, 255) == 3);
    fresh(&f, 1);                                        /* a drone: the key's root, two octaves down */
    f.cfg.harm_mode = FX_HARM_DRONE; f.cfg.harm_dest = FX_HDEST_OUT; f.cfg.root = 7;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(nlog == 2 && log_[1].note == 43);
    fresh(&f, 1);
    f.cfg.harm_mode = FX_HARM_CHORD7; f.cfg.harm_vel = 50; f.cfg.harm_dest = FX_HDEST_OUT;
    fx_note_on(&f, clk, 0, 60, 100);
    CHECK(log_[1].vel == 50);

    /* ---- everything on at once, settings changing as it plays: every on has its off, nothing out of range ---- */
    fresh(&f, 4242);
    {
        unsigned x = 12345u, j;
        for (i = 0; i < 3000; i++) {
            uint8_t *b = (uint8_t *)&f.cfg;
            x = x * 1664525u + 1013904223u;
            if (i % 50 == 0) {                          /* new settings, all of them, in range */
                f.cfg.chance = (uint8_t)(x >> 8) % 101; f.cfg.vel_rand = (uint8_t)((x >> 12) % 65);
                f.cfg.oct_pct = (uint8_t)((x >> 4) % 101); f.cfg.oct_range = 1 + (uint8_t)((x >> 6) % 2);
                f.cfg.stut_pct = (uint8_t)((x >> 9) % 101); f.cfg.stut_n = 2 + (uint8_t)((x >> 11) % 7);
                f.cfg.stut_div = (uint8_t)((x >> 13) % FX_DIV_N); f.cfg.stut_ext = (uint8_t)((x >> 15) & 1);
                f.cfg.harm_mode = (uint8_t)((x >> 3) % FX_HARM_N); f.cfg.harm_dest = (uint8_t)((x >> 5) % FX_HDEST_N);
                f.cfg.harm_dir = (uint8_t)((x >> 7) % FX_DIR_N); f.cfg.harm_pct = (uint8_t)((x >> 10) % 101);
                f.cfg.swing = (uint8_t)((x >> 14) % 76); f.cfg.jitter = (uint8_t)((x >> 16) % 41);
                f.cfg.drag = (uint8_t)((x >> 17) % 41); f.cfg.strum = (uint8_t)((x >> 18) % 81);
                f.cfg.gate_len = (uint8_t)((x >> 19) % FX_GATE_N); f.cfg.gate_rnd = (uint8_t)((x >> 20) % 101);
                f.cfg.slide_pct = (uint8_t)((x >> 21) % 101); f.cfg.rt_range = (uint8_t)((x >> 22) % 13);
                f.cfg.rt_pct = (uint8_t)((x >> 23) % 101); f.cfg.lock = (uint8_t)((x >> 24) & 1);
                f.cfg.climb = (uint8_t)((x >> 2) % 25); f.cfg.hit_pct = (uint8_t)((x >> 25) % 101);
                f.cfg.accent = (uint8_t)((x >> 26) % 101); f.cfg.ghost = (uint8_t)((x >> 27) % 101);
                f.cfg.octave = (int8_t)((int)((x >> 28) % 7) - 3); f.cfg.beat_oct = (uint8_t)((x >> 29) % 3);
                f.cfg.protect = (uint8_t)((x >> 30) & 1); f.cfg.fill_every = (uint8_t)((x >> 1) % 9);
                f.cfg.root = (uint8_t)((x >> 8) % 12); f.cfg.scale = (uint8_t)((x >> 9) % FX_SCALE_N);
                for (j = 0; j < FX_LFO_N; j++) {
                    x = x * 1664525u + 1013904223u;
                    f.cfg.lfo[j].target = (uint8_t)((x >> 8) % FX_TARGET_N); f.cfg.lfo[j].shape = (uint8_t)((x >> 12) % FX_SHAPE_N);
                    f.cfg.lfo[j].rate = (uint8_t)((x >> 16) % FX_RATE_N); f.cfg.lfo[j].depth = (uint8_t)((x >> 20) % 101);
                    f.cfg.lfo[j].pol = (uint8_t)((x >> 24) % FX_POL_N); f.cfg.lfo[j].phase = (uint8_t)((x >> 26) % 100);
                }
            }
            (void)b;
            if (i % 7 == 0) fx_clock(&f, clk);
            if (i % 400 == 0) fx_start(&f);
            {
                int n = 30 + (int)((x >> 8) % 70);
                fx_note_on(&f, clk, 0, n, 60 + (int)((x >> 4) % 60));
                run(&f, clk + (int)((x >> 16) % 90));
                fx_note_off(&f, clk, 0, n);
                run(&f, clk + (int)((x >> 12) % 60));
            }
        }
        fx_panic(&f);
        run(&f, clk + 3000);
    }
    CHECK(count(1, 255) == count(0, 255));
    for (i = 0; i < nlog; i++) CHECK(log_[i].note >= 0 && log_[i].note <= 127 && log_[i].vel >= 0 && log_[i].vel <= 127);
    {
        int b2, n2, stuck = 0;
        for (b2 = 0; b2 < 2; b2++) for (n2 = 0; n2 < 128; n2++) stuck += f.live[b2][n2];
        CHECK(stuck == 0 && nlog > 1000);
    }

    /* the game's charges: they add to the settings, and clearing them puts everything back */
    fresh(&f, 9);
    f.game.drop = 100;
    fx_note_on(&f, clk, 0, 60, 100);
    fx_note_off(&f, clk, 0, 60);
    CHECK(nlog == 0);
    fresh(&f, 9);
    f.game.stut = 100;
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, clk + 2000);
    fx_note_off(&f, clk, 0, 60);
    run(&f, clk + 2000);
    CHECK(count(1, FX_DEST_OUT) > 1 && count(1, FX_DEST_OUT) == count(0, FX_DEST_OUT));
    fresh(&f, 9);
    f.game.harm = 100;
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, clk + 200);
    CHECK(count(1, FX_DEST_LOCAL) == 0 && count(1, FX_DEST_OUT) == 2 && f.cfg.harm_mode == FX_HARM_OFF);
    fx_note_off(&f, clk, 0, 60);
    run(&f, clk + 2000);
    fresh(&f, 9);
    f.game.zone = FX_ZONE_LOW;           /* clipped: the off comes while the key is still held */
    fx_note_on(&f, clk, 0, 60, 100);
    run(&f, clk + 1000);
    CHECK(count(0, FX_DEST_OUT) == 1);
    fx_note_off(&f, clk, 0, 60);
    CHECK(count(0, FX_DEST_OUT) == 1);

    /* the game's pluck lantern: same pitch, short, harder, sometimes doubled, every on answered */
    fresh(&f, 11);
    f.game.pluck = 100;
    for (i = 0; i < 100; i++) {
        int k;
        nlog = 0;
        fx_note_on(&f, clk, 0, 61, 80);
        run(&f, clk + 400);
        CHECK(count(1, FX_DEST_OUT) >= 1 && count(1, FX_DEST_OUT) <= 2 && count(1, FX_DEST_OUT) == count(0, FX_DEST_OUT));
        for (k = 0; k < nlog; k++)
            CHECK(log_[k].note == 61 && (!log_[k].on || log_[k].vel > 60));
        fx_note_off(&f, clk, 0, 61);
        run(&f, clk + 60);
    }
    /* and its harmony with no harmony mode set is a plain fifth, outside any key */
    fresh(&f, 11);
    f.game.harm = 100;
    fx_note_on(&f, clk, 0, 61, 100);
    run(&f, clk + 200);
    CHECK(count(1, FX_DEST_OUT) == 2 && log_[1].note == 68);
    fx_note_off(&f, clk, 0, 61);

    /* grains: off by default, on the clock once turned up, never left ringing, gone when the line stops */
    {
        int k, before, ticks;
        fresh(&f, 9);
        for (k = 0; k < 2; k++) {                     /* k 1: frozen */
            f.grain_density = 100;
            f.grain_oct = 3;
            nlog = 0;                                 /* count from the first note: every off is matched */
            fx_note_on(&f, clk, 0, 60, 100);
            run(&f, clk + 30);
            fx_note_off(&f, clk, 0, 60);
            f.grain_freeze = (uint8_t)k;
            for (ticks = 0; ticks < 240; ticks++) {   /* 5 s of clock at 120 bpm */
                fx_clock(&f, clk);
                run(&f, clk + 20);
            }
            before = count(1, FX_DEST_OUT);
            CHECK(k ? before >= 100 : (before > 30 && before < 60));   /* live: only for 2 s after the note */
            for (i = 0; i < nlog; i++)
                CHECK(log_[i].note == 48 || log_[i].note == 60 || log_[i].note == 72);
            f.grain_density = 0;
            run(&f, clk + 500);
            CHECK(count(1, FX_DEST_OUT) == count(0, FX_DEST_OUT));
        }
        fx_panic(&f);
        CHECK(!f.grain_freeze && !f.hist_n);
    }
    /* how often 0: every speed leaves the line alone */
    for (i = 0; i < FX_SPEED_N; i++) {
        int k;
        fresh(&f, 5);
        f.speed = (uint8_t)i;
        f.speed_pct = 0;
        for (k = 0; k < 8; k++) {
            fx_note_on(&f, clk, 0, 60 + k, 100);
            run(&f, clk + 60);
            fx_note_off(&f, clk, 0, 60 + k);
            run(&f, clk + 63);
        }
        run(&f, clk + 2000);
        CHECK(count(1, FX_DEST_OUT) == 8 && count(0, FX_DEST_OUT) == 8);
    }
    /* speed: repeats hit again within the step, even with a short key; slowing drops notes and stretches the rest */
    {
        static const int hits[FX_SPEED_N] = { 1, 1, 1, 2, 2, 3, 4, 8, 16, 24, 32 };
        int sp;
        for (sp = 0; sp < FX_SPEED_N; sp++) {
            int k;
            fresh(&f, 5);
            f.speed = (uint8_t)sp;
            for (k = 0; k < 8; k++) {                 /* 1/16s at 120 bpm, short keys */
                fx_note_on(&f, clk, 0, 60 + k, 100);
                run(&f, clk + 40);
                fx_note_off(&f, clk, 0, 60 + k);
                run(&f, clk + 83);
            }
            run(&f, clk + 2000);
            CHECK(count(1, FX_DEST_OUT) == hits[sp]);
            CHECK(count(0, FX_DEST_OUT) == hits[sp]);   /* nothing left ringing once the sequence stops */
        }
    }

    /* chaos: drops thin the line, stutters add to it, no pitch moves, nothing is left ringing */
    {
        int mode, plain_on = 0;
        for (mode = 0; mode < 4; mode++) {
            int k, ons, moved = 0, j;
            fresh(&f, 9);
            if (mode == 1) f.cha_drop = 100;
            if (mode == 2) f.cha_stut = 100;
            if (mode == 3) { f.cha_drop = f.cha_stut = f.cha_hit = f.cha_wander = 100; }
            for (k = 0; k < 200; k++) {
                fx_note_on(&f, clk, 0, 60, 100);
                run(&f, clk + 60);
                fx_note_off(&f, clk, 0, 60);
                run(&f, clk + 65);
            }
            run(&f, clk + 3000);
            ons = count(1, FX_DEST_OUT);
            for (j = 0; j < nlog; j++)
                if (log_[j].note != 60) moved++;
            CHECK(!moved);
            CHECK(ons == count(0, FX_DEST_OUT));
            if (mode == 0) plain_on = ons;
            if (mode == 0) CHECK(ons == 200);
            if (mode == 1) CHECK(ons > 20 && ons < 90);
            if (mode == 2) CHECK(ons > plain_on + 100);
        }
    }

    /* the game's new lanterns: ratchet doubles, half drops, grains spray, chaos upsets; no pitch moves */
    {
        int mode;
        for (mode = 0; mode < 4; mode++) {
            int k, ons, moved = 0, j;
            fresh(&f, 11);
            if (mode == 0) f.game.rat = 100;
            if (mode == 1) f.game.half = 100;
            if (mode == 2) f.game.grain = 100;
            if (mode == 3) f.game.chaos = 100;
            for (k = 0; k < 100; k++) {
                fx_note_on(&f, clk, 0, 60, 100);
                run(&f, clk + 60);
                fx_note_off(&f, clk, 0, 60);
                run(&f, clk + 65);
            }
            memset((void *)&f.game, 0, sizeof f.game);        /* the game left */
            run(&f, clk + 3000);
            ons = count(1, FX_DEST_OUT);
            for (j = 0; j < nlog; j++)
                if (log_[j].note != 60) moved++;
            CHECK(!moved);
            CHECK(ons == count(0, FX_DEST_OUT));
            if (mode == 0) CHECK(ons > 145 && ons < 195);
            if (mode == 1) CHECK(ons == 50);
            if (mode == 2) CHECK(ons > 120);
            if (mode == 3) CHECK(ons > 110);
        }
    }

    /* the MASTER knob: at 0 no chaos whatever the page says; up, chaos even with the page at 0 */
    {
        int mode;
        for (mode = 0; mode < 2; mode++) {
            int k, ons;
            fresh(&f, 13);
            f.cha_knob = 1;
            f.cha_amount = mode ? 100 : 0;
            if (!mode) f.cha_drop = f.cha_stut = f.cha_hit = 100;
            for (k = 0; k < 200; k++) {
                fx_note_on(&f, clk, 0, 60, 100);
                run(&f, clk + 60);
                fx_note_off(&f, clk, 0, 60);
                run(&f, clk + 65);
            }
            run(&f, clk + 3000);
            ons = count(1, FX_DEST_OUT);
            CHECK(ons == count(0, FX_DEST_OUT));
            CHECK(mode ? ons != 200 : ons == 200);
        }
    }

    printf(fails ? "core_test: %d FAILED\n" : "core_test: all ok\n", fails);
    return fails != 0;
}
