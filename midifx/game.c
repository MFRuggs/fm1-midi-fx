/* SPDX-License-Identifier: MPL-2.0 */
/* MOTH RUN: a side scroller on the screen that plays the effects. The keys are altitude (low key, low flight),
 * lanterns charge an effect that then fades, pillars break the line up for a few beats, and the height flown shapes
 * the notes. It only moves fx.game, never the settings, so leaving the game puts everything back.
 * The world scrolls with the sequencer's tempo: 40 pixels a beat. Part of app.c. */

#define GW 240                            /* the playfield */
#define GH 144
#define MOTH_X 36
#define MOTH_W 12
#define MOTH_H 8
#define BEAT_PX 40
#define NOBJ_G 20
#define LANTERN_ADD 25
#define NBIT 24
enum { L_STUT, L_HARM, L_OCT, L_PLUCK, L_RAT, L_HALF, L_GRAIN, L_CHAOS, L_N };
#define L_SHIELD L_N                      /* not an effect: it takes the next pillar's knock */
static const char *const L_NAME[L_N + 1] = {"STUTTER", "HARMONY", "OCTAVE", "PLUCK", "RATCHET", "HALF", "GRAINS", "CHAOS", "SHIELD"};
static const char *const L_CHAR[L_N + 1] = {"S", "H", "O", "P", "R", "T", "G", "C", "D"};
static const uint16_t L_COL[L_N + 1] = {RGB(255, 120, 60), RGB(120, 220, 120), RGB(90, 180, 255), RGB(220, 130, 255),
                                        RGB(255, 80, 90), RGB(80, 220, 210), RGB(200, 230, 90), RGB(255, 140, 200),
                                        RGB(255, 215, 80)};

typedef struct {
    uint8_t used, pillar, kind, top;      /* a pillar (top: from the top, or the floor) or a lantern of a kind */
    int16_t y, h;
    int32_t x;                            /* pixels * 256 */
} gobj_t;

static struct {
    uint8_t on;
    uint8_t charge[L_N], drop, shield, turn;
    int16_t last_y;                       /* the last lantern's height: the next one is elsewhere */
    int32_t y, to;                        /* the moth: where it is (pixels * 256), where the last key sends it */
    int32_t spawn, fade, heal;            /* distance gathered (pixels * 256) toward the next of each */
    uint32_t last, keys, rng;
    uint32_t caught, streak, best;
    gobj_t o[NOBJ_G];
    uint32_t dist;                        /* how far flown (pixels * 256): the scenery's scroll */
    int16_t trail[8];                     /* where the moth has been */
    struct { int16_t x, y; int8_t vx, vy; uint8_t life; uint16_t col; } bit[NBIT];   /* sparks and rubble */
} game;

static uint32_t g_rand(uint32_t n)
{
    uint32_t x = game.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    game.rng = x;
    return (x >> 8) % n;
}

static void game_to_fx(void)              /* single bytes: the tick reads them whenever a note comes */
{
    int y = game.y >> 8;
    fx.game.stut = game.charge[L_STUT];
    fx.game.harm = game.charge[L_HARM];
    fx.game.oct = game.charge[L_OCT];
    fx.game.pluck = game.charge[L_PLUCK];
    fx.game.rat = game.charge[L_RAT];
    fx.game.half = game.charge[L_HALF];
    fx.game.grain = game.charge[L_GRAIN];
    fx.game.chaos = game.charge[L_CHAOS];
    fx.game.drop = game.drop;
    fx.game.zone = (uint8_t)(y + MOTH_H / 2 < GH / 3 ? FX_ZONE_HIGH : y + MOTH_H / 2 >= GH * 2 / 3 ? FX_ZONE_LOW : FX_ZONE_MID);
}

static void game_burst(int32_t x, int32_t y, uint16_t col)
{
    uint32_t i, n = 0;
    for (i = 0; i < NBIT && n < 12u; i++) {
        if (game.bit[i].life)
            continue;
        game.bit[i].x = (int16_t)x;
        game.bit[i].y = (int16_t)y;
        game.bit[i].vx = (int8_t)((int32_t)g_rand(7) - 3);
        game.bit[i].vy = (int8_t)((int32_t)g_rand(7) - 3);
        game.bit[i].life = (uint8_t)(8 + g_rand(8));
        game.bit[i].col = col;
        n++;
    }
}

static void game_start(uint32_t now)
{
    uint32_t i;
    game.on = 1;
    game.y = game.to = (GH / 2 - MOTH_H / 2) << 8;
    game.spawn = game.fade = game.heal = 0;
    game.last = now;
    game.keys = plat_keys();
    game.rng = plat_ticks24() | 1u;
    game.caught = game.streak = 0;
    game.drop = game.shield = 0;
    for (i = 0; i < L_N; i++)
        game.charge[i] = 0;
    for (i = 0; i < NOBJ_G; i++)
        game.o[i].used = 0;
    for (i = 0; i < NBIT; i++)
        game.bit[i].life = 0;
    for (i = 0; i < 8u; i++)
        game.trail[i] = (int16_t)(game.y >> 8);
    game.dist = 0;
    game_to_fx();
}

static void game_stop(void)
{
    game.on = 0;
    fx.game.stut = fx.game.harm = fx.game.oct = fx.game.pluck = fx.game.drop = fx.game.zone = 0;
    fx.game.rat = fx.game.half = fx.game.grain = fx.game.chaos = 0;
}

static gobj_t *game_free(void)
{
    uint32_t i;
    for (i = 0; i < NOBJ_G; i++)
        if (!game.o[i].used) {
            game.o[i].used = 1;
            game.o[i].x = GW << 8;
            return &game.o[i];
        }
    return 0;
}

/* every half beat: a lantern, at a height away from the last one's; every fifth time a pillar instead */
static void game_spawn(void)
{
    gobj_t *o = game_free();
    int32_t y;
    if (!o)
        return;
    o->pillar = (uint8_t)(++game.turn % 5u == 0);
    if (o->pillar) {
        o->top = (uint8_t)g_rand(2);
        o->h = (int16_t)(44 + g_rand(40));
        o->y = (int16_t)(o->top ? 0 : GH - o->h);
        return;
    }
    y = 4 + (int32_t)g_rand(GH - 22);
    if (y - game.last_y < 36 && game.last_y - y < 36)
        y = 4 + (y - 4 + 60) % (GH - 22);
    game.last_y = (int16_t)y;
    o->kind = (uint8_t)(g_rand(100) < 6u ? L_SHIELD : g_rand(L_N));
    o->h = 14;
    o->y = (int16_t)y;
}

static void game_step(uint32_t now)
{
    uint32_t i, k, keys = plat_keys(), fresh = keys & ~game.keys;
    int32_t dt = (int32_t)(now - game.last), dx, y;
    game.keys = keys;
    for (k = 0; k < NKEYS; k++)           /* the highest of the keys just pressed: its height */
        if (fresh & (1u << k))
            game.to = (int32_t)((GH - MOTH_H - 4) - k * (GH - MOTH_H - 8) / (NKEYS - 1)) << 8;
    if (dt <= 0)
        return;
    if (dt > 100)
        dt = 100;
    game.last = now;
    game.y += (game.to - game.y) * dt / 120;
    dx = (int32_t)fx_bpm_x10(&fx) * dt * 32 / 1875;   /* pixels * 256: BEAT_PX a beat */
    game.spawn += dx;
    game.dist += (uint32_t)dx;
    for (i = 7; i > 0; i--)
        game.trail[i] = game.trail[i - 1];
    game.trail[0] = (int16_t)(game.y >> 8);
    for (i = 0; i < NBIT; i++)
        if (game.bit[i].life) {
            game.bit[i].life--;
            game.bit[i].x = (int16_t)(game.bit[i].x + game.bit[i].vx);
            game.bit[i].y = (int16_t)(game.bit[i].y + game.bit[i].vy);
        }
    if (game.spawn >= (BEAT_PX / 2) << 8) {           /* something new every half beat */
        game.spawn -= (BEAT_PX / 2) << 8;
        game_spawn();
    }
    for (game.fade += dx; game.fade >= 6554; game.fade -= 6554)     /* a full charge lasts 64 beats */
        for (i = 0; i < L_N; i++)
            if (game.charge[i])
                game.charge[i]--;
    for (game.heal += dx; game.heal >= 585; game.heal -= 585)       /* a knock wears off in 4 beats */
        if (game.drop)
            game.drop--;
    y = game.y >> 8;
    for (i = 0; i < NOBJ_G; i++) {
        gobj_t *o = &game.o[i];
        int32_t x, w;
        if (!o->used)
            continue;
        o->x -= dx;
        x = o->x >> 8;
        w = o->pillar ? 12 : 14;
        if (x + w < 0) {
            o->used = 0;
            continue;
        }
        if (x >= MOTH_X + MOTH_W || x + w <= MOTH_X || o->y >= y + MOTH_H || o->y + o->h <= y)
            continue;
        o->used = 0;
        if (o->pillar && game.shield) {
            game.shield = 0;
            game_burst(x + 6, y + 4, L_COL[L_SHIELD]);
            app_say("SHIELD", "SAVED YOU");
        } else if (!o->pillar && o->kind == L_SHIELD) {
            game.shield = 1;
            game_burst(x + 7, o->y + 7, L_COL[L_SHIELD]);
            app_say("SHIELD", "ON");
        } else if (o->pillar) {
            game.drop = 70;
            game.streak = 0;
            game_burst(MOTH_X + 8, y + 4, RGB(200, 200, 215));
            app_say("BONK", "");
        } else {
            int c = game.charge[o->kind] + LANTERN_ADD;
            game.charge[o->kind] = (uint8_t)(c > 100 ? 100 : c);
            game.caught++;
            game_burst(x + 7, o->y + 7, L_COL[o->kind]);
            if (++game.streak > game.best)
                game.best = game.streak;
            app_say(L_NAME[o->kind], "UP");
        }
    }
    game_to_fx();
}

/* ------------------------------------------------------------ pictures --- */
static void g_disc(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    int32_t dy, dx = 0;
    for (dy = -r; dy <= r; dy++) {
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r + r)
            dx++;
        while (dx > 0 && dx * dx + dy * dy > r * r + r)
            dx--;
        cv_rect(cx - dx, cy + dy, 2 * dx + 1, 1, c);
    }
}

static uint32_t g_hash(uint32_t n)        /* the same scattering every time: stars and hills take no memory */
{
    n = (n ^ 61u) ^ (n >> 16);
    n *= 9u;
    n ^= n >> 4;
    n *= 0x27D4EB2Du;
    return n ^ (n >> 15);
}

static void g_hills(int32_t scroll, int32_t base, int32_t vary, int32_t wide, uint16_t c)
{
    int32_t x;
    for (x = 0; x < GW; x += 4) {
        int32_t at = x + scroll, k = at / wide, f = at % wide;
        int32_t a = (int32_t)(g_hash((uint32_t)(k + vary)) % (uint32_t)vary);
        int32_t b = (int32_t)(g_hash((uint32_t)(k + 1 + vary)) % (uint32_t)vary);
        int32_t h = base + a + (b - a) * f / wide;
        cv_rect(x, GH - h, 4, h, c);
    }
}

static void g_scenery(uint32_t now, int32_t scrolled, int best)
{
    int32_t i, beat;
    int hurt = game.drop > 40;
    for (i = 0; i < 8; i++) {             /* the sky, lighter toward the ground; it takes the fullest charge's tint */
        int32_t r = 6 + i * 4, g = 8 + i * 2, b = 30 + i * 8;
        if (best >= 0) {
            static const uint8_t TINT[L_N][3] = {{50, 10, 0}, {0, 40, 10}, {0, 20, 50}, {40, 0, 45},
                                                 {55, 0, 5}, {0, 35, 35}, {30, 40, 0}, {50, 5, 30}};
            r += TINT[best][0] * i * game.charge[best] / 700;
            g += TINT[best][1] * i * game.charge[best] / 700;
            b += TINT[best][2] * i * game.charge[best] / 700;
        }
        if (hurt)
            r += 50;
        cv_rect(0, i * (GH / 8), GW, GH / 8, RGB(r > 255 ? 255 : r, g, b > 255 ? 255 : b));
    }
    beat = fx.have_pulse && fx.pos >= 0 ? fx.pos % 24 < 6 : (scrolled % BEAT_PX) < 10;   /* the moon swells on the beat */
    g_disc(188, 30, beat ? 17 : 15, RGB(60, 60, 90));
    g_disc(188, 30, 12, RGB(245, 240, 205));
    g_disc(193, 26, 9, RGB(60, 60, 90));
    for (i = 0; i < 36; i++) {            /* stars: near ones faster and brighter, some twinkle */
        uint32_t h = g_hash((uint32_t)i + 7u);
        int32_t near = i & 1, x = (int32_t)(h % 240u) - (scrolled >> (near ? 2 : 3)) % 240, yy = (int32_t)((h >> 9) % 96u);
        if (x < 0)
            x += 240;
        if (((now >> 8) + (h >> 20)) % 9u)
            cv_rect(x, yy, near ? 2 : 1, near ? 2 : 1, near ? RGB(235, 235, 255) : RGB(130, 130, 175));
    }
    g_hills(scrolled / 4, 22, 34, 48, hurt ? RGB(70, 20, 40) : RGB(30, 28, 70));
    g_hills(scrolled / 2, 8, 22, 28, hurt ? RGB(50, 10, 25) : RGB(14, 30, 48));
    for (i = -(scrolled % 8); i < GW; i += 8) {   /* grass, going by at the moth's own speed */
        cv_line(i, GH - 1, i + 2, GH - 7, RGB(50, 110, 80));
        cv_line(i + 3, GH - 1, i + 2, GH - 4, RGB(70, 140, 90));
    }
}

static void g_pillar(const gobj_t *o, int32_t x)
{
    int32_t j, tip = o->top ? o->h - 5 : o->y;
    cv_rect(x, o->y, 12, o->h, RGB(96, 92, 112));
    cv_rect(x, o->y, 3, o->h, RGB(160, 156, 180));
    cv_rect(x + 9, o->y, 3, o->h, RGB(60, 56, 76));
    for (j = o->y + 6; j < o->y + o->h - 2; j += 9)
        cv_rect(x, j, 12, 1, RGB(48, 44, 62));
    cv_rect(x - 2, tip, 16, 5, RGB(176, 172, 194));                 /* the cap at its free end */
    cv_rect(x - 2, o->top ? tip + 4 : tip, 16, 2, RGB(90, 170, 100));  /* moss */
}

static void g_lantern(const gobj_t *o, int32_t x, uint32_t now)
{
    uint16_t c = L_COL[o->kind], dim = (uint16_t)((c >> 1) & 0x7BEFu), faint = (uint16_t)((c >> 2) & 0x39E7u);
    int32_t phase = (int32_t)((now / 80u + (uint32_t)o->y) % 6u), pulse = phase < 3 ? phase : 5 - phase;
    g_disc(x + 7, o->y + 7, 10 + pulse, faint);
    g_disc(x + 7, o->y + 7, 8 + pulse / 2, dim);
    g_disc(x + 7, o->y + 7, 7, c);
    cv_rect(x + 4, o->y - 2, 7, 2, RGB(230, 210, 150));
    cv_text(x + 8 - text_w(&FONT_XS, L_CHAR[o->kind]) / 2, o->y, &FONT_XS, L_CHAR[o->kind], C_BLACK);
}

static void g_moth(int32_t y, uint32_t now, int best)
{
    int32_t i, flap = (int32_t)((now / 70u) % 4u), lift = flap == 0 ? -5 : flap == 2 ? 3 : -1;
    uint16_t glow = best >= 0 ? L_COL[best] : (uint16_t)RGB(255, 230, 150);
    for (i = 7; i > 0; i--) {             /* its dust, in the colour of what is charged most */
        int32_t s = i < 3 ? 3 : i < 6 ? 2 : 1;
        cv_rect(MOTH_X - 4 * i, game.trail[i] + 3 + (i & 1) * 2, s, s, (uint16_t)(i < 4 ? glow : (glow >> 1) & 0x7BEFu));
    }
    if (game.shield) {                    /* a gold ring round it */
        g_disc(MOTH_X + 9, y + 3, 13, L_COL[L_SHIELD]);
        g_disc(MOTH_X + 9, y + 3, 11, RGB(50, 40, 40));
    }
    g_disc(MOTH_X + 2, y + 2 + lift, 5, RGB(176, 150, 130));           /* the far wing */
    g_disc(MOTH_X + 7, y + 1 + lift, 6, RGB(232, 208, 170));           /* the near wing, its eye spot */
    g_disc(MOTH_X + 7, y + lift, 2, glow);
    cv_rect(MOTH_X + 1, y + 3, 12, 5, RGB(120, 88, 70));
    for (i = 3; i < 9; i += 3)
        cv_rect(MOTH_X + i, y + 3, 1, 5, RGB(80, 56, 46));
    g_disc(MOTH_X + 13, y + 4, 3, RGB(250, 232, 200));
    cv_rect(MOTH_X + 14, y + 3, 2, 2, C_BLACK);
    cv_line(MOTH_X + 13, y + 1, MOTH_X + 18, y - 4, RGB(250, 232, 200));
    cv_line(MOTH_X + 15, y + 2, MOTH_X + 21, y - 1, RGB(250, 232, 200));
}

static void game_draw(uint32_t now)
{
    char t[16];
    uint32_t i;
    int32_t y = game.y >> 8, x, scrolled = (int32_t)(game.dist >> 8);
    int32_t shake = game.drop > 55 ? (int32_t)((now / 40u) & 1u) * 6 - 3 : 0;
    int best = -1;
    for (i = 0; i < L_N; i++)
        if (game.charge[i] && (best < 0 || game.charge[i] > game.charge[best]))
            best = (int)i;
    theme(0);                             /* (moon cream; the menus' night) */
    cv_begin(240, 32, NIGHT);
    if (now < ui.msg_until) {
        x = cv_text(10, 6, &FONT_B, ui.msg[0], C_WHITE);
        cv_text(x + 8, 6, &FONT_B, ui.msg[1], C_HI);
    } else {
        cv_text(10, 6, &FONT_B, "MOTH RUN", C_WHITE);
        if (game.streak > 1u) {
            char s[16];
            s[0] = 'x';
            int_text((int32_t)game.streak, s + 1);
            cv_text(140, 6, &FONT_B, s, RGB(120, 220, 120));
        }
        int_text((int32_t)game.caught, t);
        cv_text(230 - text_w(&FONT_B, t), 6, &FONT_B, t, C_HI);
    }
    cv_blit(0, 0);
    cv_begin(GW, GH, C_BLACK);
    g_scenery(now, scrolled, best);
    for (x = 0; x < GW; x += 12) {        /* the zones: up here the notes slide, down there they are clipped short */
        cv_rect(x - scrolled % 12, GH / 3, 3, 1, RGB(90, 90, 130));
        cv_rect(x - scrolled % 12, GH * 2 / 3, 3, 1, RGB(90, 90, 130));
    }
    cv_text(4, 2, &FONT_XS, "SLIDE", RGB(150, 150, 190));
    cv_text(4, GH - 22, &FONT_XS, "CHOP", RGB(150, 150, 190));
    for (i = 0; i < NOBJ_G; i++) {
        const gobj_t *o = &game.o[i];
        if (!o->used)
            continue;
        x = (o->x >> 8) + shake;
        if (o->pillar)
            g_pillar(o, x);
        else
            g_lantern(o, x, now);
    }
    g_moth(y + shake, now, best);
    for (i = 0; i < NBIT; i++)
        if (game.bit[i].life) {
            int32_t s = game.bit[i].life > 7 ? 3 : 2;
            cv_rect(game.bit[i].x, game.bit[i].y, s, s, game.bit[i].col);
        }
    cv_blit(0, 36);
    cv_begin(240, 60, HILL);              /* what is charged right now, in five lamps each, two columns */
    for (i = 0; i < L_N; i++) {
        int32_t rx = (int32_t)(i / 4u) * 122, ry = 1 + (int32_t)(i % 4u) * 14, k;
        cv_text(rx + 2, ry, &FONT_XS, L_NAME[i], game.charge[i] ? L_COL[i] : C_DIM);
        for (k = 0; k < 5; k++)
            cv_rect(rx + 62 + k * 11, ry + 3, 9, 8, game.charge[i] > (uint8_t)(k * 20) ? L_COL[i] : C_LINE);
    }
    cv_blit(0, 180);
}
