/* Wheelie Up.
 *
 *   wheelieup                  play (window)
 *   wheelieup --selftest       run the rule, art, sound, score-table and replay checks, no window
 *   wheelieup --snapshot DIR   render scripted screens to DIR/{title,play,over,scores}.bmp
 *   wheelieup --icon FILE      render the 1024x1024 app icon to FILE (.bmp)
 */
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "art.h"
#include "audio.h"
#include "fx.h"
#include "save.h"
#include "sim.h"

#define STEP_NS (1000000000ull / SIM_HZ)
#define OVER_MENU_NS 600000000ull       /* game-over menu waits this long (no accidental restart) */
#define REPLAY_END_NS 1500000000ull     /* linger after a replay's fall before moving on */
#define FAST_FORWARD 4

/* ---------------------------------------------------------------- drawing */

static double lerp(double a, double b, double t) { return a + (b - a) * t; }

static void color(SDL_Renderer *r, int R, int G, int B, int A) {
    SDL_SetRenderDrawColor(r, (Uint8)R, (Uint8)G, (Uint8)B, (Uint8)A);
}

static void fill(SDL_Renderer *r, double x, double y, double w, double h) {
    SDL_FRect f = {(float)x, (float)y, (float)w, (float)h};
    SDL_RenderFillRect(r, &f);
}

static void text(SDL_Renderer *r, double x, double y, const char *s) {
    SDL_RenderDebugText(r, (float)x, (float)y, s);
}

static void text_centered(SDL_Renderer *r, double cx, double y, const char *s) {
    text(r, cx - strlen(s) * 4.0, y, s);
}

/* Centered text drawn `scale` times bigger (the debug font is 8x8). */
static void big_text(SDL_Renderer *r, double cx, double y, float scale, const char *s) {
    SDL_SetRenderScale(r, scale, scale);
    text(r, (cx - strlen(s) * 4.0 * scale) / scale, y / scale, s);
    SDL_SetRenderScale(r, 1, 1);
}

static void draw_hud(SDL_Renderer *r, const Sim *s, bool debug) {
    const Player *p = &s->p;
    char buf[160];

    color(r, 0, 0, 0, 150);
    fill(r, 0, 0, VIEW_W, 18);
    color(r, 236, 236, 246, 255);
    snprintf(buf, sizeof buf, "FLOOR %d   BEST %d   SCORE %d   BEST COMBO %d",
             p->floor, p->best_floor, sim_score(s), p->best_combo);
    text(r, 8, 5, buf);

    /* combo meter on the left wall */
    const double mx = 30, my = 60, mw = 24, mh = 200;
    color(r, 10, 10, 22, 210);
    fill(r, mx - 2, my - 2, mw + 4, mh + 4);
    if (p->combo_timer > 0) {
        double t = p->combo_timer / (double)COMBO_TICKS;
        color(r, 255, 80 + (int)(150 * t), 60, 255);
        fill(r, mx, my + mh * (1 - t), mw, mh * t);
        color(r, 255, 255, 255, 255);
        snprintf(buf, sizeof buf, "%d", p->combo_floors);
        text_centered(r, mx + mw / 2, my + mh + 10, buf);
        snprintf(buf, sizeof buf, "x%d", p->combo_jumps);
        text_centered(r, mx + mw / 2, my + mh + 22, buf);
    }

    /* pace pips on the right wall */
    const double pcx = FIELD_RIGHT + (VIEW_W - FIELD_RIGHT) / 2;
    color(r, 236, 236, 246, 255);
    text_centered(r, pcx, 58, "PACE");
    for (int i = 0; i < MAX_PACE; i++) {
        double y = 230 - i * 30;
        color(r, 10, 10, 22, 210);
        fill(r, pcx - 9, y - 1, 18, 22);
        if (i < s->pace) {
            color(r, 255, 120 + i * 20, 90, 255);
            fill(r, pcx - 7, y + 1, 14, 18);
        }
    }

    if (p->praise_timer > 0) {
        int a = p->praise_timer < 20 ? p->praise_timer * 12 : 255;
        color(r, 255, 222, 120, a);
        big_text(r, VIEW_W / 2.0, 140, 3.f, sim_praise_word(p->praise_tier));
        snprintf(buf, sizeof buf, "%d FLOOR COMBO  +%d", p->last_combo, p->last_combo * p->last_combo);
        color(r, 255, 240, 200, a);
        text_centered(r, VIEW_W / 2.0, 176, buf);
    }

    if (s->faster_timer > 0 && (s->faster_timer / 8) % 2 == 0) {
        color(r, 255, 132, 112, 255);
        big_text(r, VIEW_W / 2.0, 300, 3.f, "FASTER!");
    }

    if (debug) {
        color(r, 0, 0, 0, 150);
        fill(r, 0, VIEW_H - 30, VIEW_W, 30);
        color(r, 180, 255, 205, 255);
        snprintf(buf, sizeof buf, "vx %+6.2f vy %+6.2f  feet@%4.0f  %s  pace %d  t %.1fs",
                 p->vx, p->vy, sim_screen_y(s), p->grounded ? "GROUND" : "AIR   ",
                 s->pace, s->tick / (double)SIM_HZ);
        text(r, 8, VIEW_H - 26, buf);
        snprintf(buf, sizeof buf, "jump vy %+6.1f  jumps %d  hold-jump %s  sound %s [M]  [R]estart [Tab] [Esc]",
                 p->last_jump_vy, p->jumps, s->hold_to_jump ? "ON" : "off", audio_muted() ? "off" : "on");
        text(r, 8, VIEW_H - 13, buf);
    }
}

/* ---------------------------------------------------------------- menus and screens */

#define MENU_MAX 8

typedef struct {
    char item[MENU_MAX][32];
    bool enabled[MENU_MAX];
    int id[MENU_MAX];           /* what each line does */
    int n, sel;
} Menu;

static void menu_clear(Menu *m) { memset(m, 0, sizeof *m); }

static void menu_add(Menu *m, int id, bool enabled, const char *label) {
    if (m->n >= MENU_MAX) return;
    snprintf(m->item[m->n], sizeof m->item[0], "%s", label);
    m->enabled[m->n] = enabled;
    m->id[m->n] = id;
    m->n++;
}

static void menu_move(Menu *m, int d) {
    for (int k = 0; k < m->n; k++) {
        m->sel = (m->sel + d + m->n) % m->n;
        if (m->enabled[m->sel]) return;
    }
}

static int menu_id(const Menu *m) { return m->n ? m->id[m->sel] : -1; }

static void draw_menu(SDL_Renderer *r, const Menu *m, double y, double time) {
    const double cx = VIEW_W / 2.0;
    for (int i = 0; i < m->n; i++, y += 30) {
        if (i == m->sel) {
            int pulse = 200 + (int)(55 * sin(time * 6));
            color(r, 255, pulse, 110, 255);
            char buf[48];
            snprintf(buf, sizeof buf, "> %s <", m->item[i]);
            big_text(r, cx, y, 2.f, buf);
        } else {
            if (m->enabled[i]) color(r, 220, 224, 245, 255);
            else color(r, 110, 112, 140, 255);
            big_text(r, cx, y, 2.f, m->item[i]);
        }
    }
}

static void dim(SDL_Renderer *r, int alpha) {
    color(r, 8, 6, 20, alpha);
    fill(r, 0, 0, VIEW_W, VIEW_H);
}

static void draw_title(SDL_Renderer *r, const Menu *m, double time, bool pad) {
    const double cx = VIEW_W / 2.0;
    dim(r, 150);
    color(r, 24, 40, 56, 255);                      /* drop shadow */
    big_text(r, cx + 4, 74, 5.5f, "WHEELIE UP");
    color(r, 132, 236, 196, 255);
    big_text(r, cx, 70, 5.5f, "WHEELIE UP");
    color(r, 255, 222, 120, 255);
    text_centered(r, cx, 140, "ROLL AND JUMP AS HIGH AS YOU CAN. CHAIN BIG COMBOS!");
    draw_menu(r, m, 190, time);
    color(r, 200, 204, 230, 255);
    text_centered(r, cx, 430, "ARROWS OR A/D RUN   SPACE JUMP   ESC PAUSE   M MUTE");
    text_centered(r, cx, 446, pad ? "GAMEPAD READY: STICK OR D-PAD RUN, A JUMP, START PAUSE"
                                  : "GAMEPADS WORK TOO");
}

static void format_date(int64_t when, char *buf, size_t n) {
    if (when <= 0) { snprintf(buf, n, "-"); return; }
    time_t t = (time_t)when;
    struct tm *tm = localtime(&t);
    if (!tm || !strftime(buf, n, "%Y-%m-%d", tm)) snprintf(buf, n, "-");
}

static void draw_scores(SDL_Renderer *r, const Scores *sc, int highlight, double time) {
    const double cx = VIEW_W / 2.0;
    char buf[96], date[24];
    dim(r, 215);
    color(r, 255, 222, 120, 255);
    big_text(r, cx, 50, 4.f, "HIGH SCORES");
    color(r, 150, 154, 190, 255);
    snprintf(buf, sizeof buf, "%-4s %8s %7s %7s   %-10s", "", "SCORE", "FLOOR", "COMBO", "DATE");
    text_centered(r, cx, 112, buf);
    if (sc->n == 0) {
        color(r, 220, 224, 245, 255);
        text_centered(r, cx, 200, "NO RUNS YET. GO CLIMB!");
    }
    for (int i = 0; i < sc->n; i++) {
        const ScoreEntry *e = &sc->e[i];
        format_date(e->when, date, sizeof date);
        snprintf(buf, sizeof buf, "%2d.  %8d %7d %7d   %-10s", i + 1, e->score, e->floor, e->combo, date);
        if (i == highlight) color(r, 255, 200 + (int)(55 * sin(time * 6)), 110, 255);
        else if (i == 0) color(r, 132, 236, 196, 255);
        else color(r, 220, 224, 245, 255);
        text_centered(r, cx, 136 + i * 22, buf);
    }
    color(r, 200, 204, 230, 255);
    text_centered(r, cx, 440, "PRESS SPACE, ENTER OR ESC");
}

static void draw_game_over(SDL_Renderer *r, const Sim *s, int top_score, int rank, const Menu *m,
                           double time) {
    const Player *p = &s->p;
    char buf[96];
    const double cx = VIEW_W / 2.0;

    dim(r, 200);
    color(r, 255, 132, 112, 255);
    big_text(r, cx, 40, 4.f, "GAME OVER");

    color(r, 220, 224, 245, 255);
    snprintf(buf, sizeof buf, "FLOOR %d  x10  = %d", p->floor, p->floor * FLOOR_POINTS);
    text_centered(r, cx, 110, buf);
    snprintf(buf, sizeof buf, "COMBO POINTS     = %d", p->combo_points);
    text_centered(r, cx, 126, buf);
    snprintf(buf, sizeof buf, "BEST COMBO %d FLOORS   HIGHEST FLOOR %d", p->best_combo, p->best_floor);
    text_centered(r, cx, 148, buf);

    color(r, 255, 222, 120, 255);
    snprintf(buf, sizeof buf, "%d", sim_score(s));
    big_text(r, cx, 172, 5.f, buf);

    if (rank == 0) {
        color(r, 132, 236, 196, 255);
        big_text(r, cx, 226, 2.f, "NEW BEST!");
    } else if (rank > 0) {
        color(r, 132, 236, 196, 255);
        snprintf(buf, sizeof buf, "#%d ON THE TABLE", rank + 1);
        big_text(r, cx, 226, 2.f, buf);
    } else {
        color(r, 200, 204, 230, 255);
        snprintf(buf, sizeof buf, "BEST %d", top_score);
        big_text(r, cx, 226, 2.f, buf);
    }
    if (m) draw_menu(r, m, 280, time);
}

static void draw_pause(SDL_Renderer *r, const Menu *m, double time) {
    dim(r, 170);
    color(r, 236, 236, 246, 255);
    big_text(r, VIEW_W / 2.0, 120, 5.f, "PAUSED");
    draw_menu(r, m, 220, time);
}

static void draw_replay_hud(SDL_Renderer *r, const Sim *s, bool fast, double time) {
    char buf[64];
    color(r, 0, 0, 0, 150);
    fill(r, 0, 0, VIEW_W, 18);
    color(r, 236, 236, 246, 255);
    snprintf(buf, sizeof buf, "FLOOR %d   SCORE %d", s->p.floor, sim_score(s));
    text(r, 8, 5, buf);
    if (fmod(time, 1.0) < 0.6) {
        color(r, 255, 110, 110, 255);
        text(r, VIEW_W - 8 - 8 * 12, 5, fast ? "REPLAY  x4 >>" : "REPLAY  >");
    }
    color(r, 0, 0, 0, 150);
    fill(r, 0, VIEW_H - 18, VIEW_W, 18);
    color(r, 200, 204, 230, 255);
    text_centered(r, VIEW_W / 2.0, VIEW_H - 13, "SPACE/A: FAST FORWARD    ESC/B: BACK");
}

/* ---------------------------------------------------------------- look: animation and effects */

typedef struct {
    Fx fx;
    double time;                /* seconds of rendering */
    double run_phase;           /* advances with running speed */
    double blink;               /* seconds until the next blink */
    double squash;              /* >0 squashed (landing), <0 stretched (jump) */
    bool quiet;                 /* background demo: no sound */
    int who;                    /* which character is drawn */
} Look;

static void look_reset(Look *L) {
    fx_clear(&L->fx);
    L->run_phase = 0;
    L->blink = 2.5;
    L->squash = 0;
}

static double feet_cx(const Player *p) { return p->x; }

/* React to what happened in the last sim tick: sounds, particles, squash. */
#define SFX(...) do { if (!L->quiet) audio_play(__VA_ARGS__); } while (0)

static void on_events(Look *L, const Sim *s) {
    const Player *p = &s->p;
    uint32_t ev = s->events;
    if (!ev) return;
    if (ev & EV_JUMP) {
        int snd = p->last_jump_vy < JUMP_SPIN_VY ? SFX_JUMP2 : p->last_jump_vy < -15 ? SFX_JUMP1 : SFX_JUMP0;
        SFX(snd, 0.7f, 1.0f);
        fx_dust(&L->fx, feet_cx(p), p->y, 6, p->vx / SPEED_CAP);
        L->squash = -0.22;
    }
    if (ev & EV_LAND) {
        double k = fmin(1.0, s->land_speed / SPEED_CAP);
        SFX(SFX_LAND, 0.25f + 0.45f * (float)k, 0.9f + 0.2f * (float)(1 - k));
        fx_dust(&L->fx, feet_cx(p), p->y, 3 + (int)(7 * k), p->vx / SPEED_CAP);
        L->squash = 0.08 + 0.22 * k;
    }
    if (ev & EV_WALL) {
        bool left = p->x <= WALL_LEFT + 1;
        SFX(SFX_WALL, 0.3f + 0.4f * (float)fmin(1.0, s->wall_speed / SPEED_CAP), 1.0f);
        fx_wall_puff(&L->fx, left ? FIELD_LEFT : FIELD_RIGHT, p->y - PLAYER_H / 2.0, left ? 1 : -1);
    }
    if (ev & EV_COMBO_UP)
        SFX(SFX_COMBO, 0.5f, 1.0f + 0.04f * (float)(p->combo_floors > 30 ? 30 : p->combo_floors));
    if (ev & EV_COMBO_END) {
        int tier = p->praise_tier;
        SFX(SFX_PRAISE0 + tier, 0.8f, 1.0f);
        if (tier >= 3) {
            int n = 16 * tier - 32;
            fx_sparks(&L->fx, VIEW_W / 2.0, s->view_top + 150, n > 120 ? 120 : n, tier);
            fx_shake(&L->fx, 0.25f, 1.5f + 0.5f * tier);
        }
    }
    if (ev & EV_FASTER) SFX(SFX_FASTER, 0.6f, 1.0f);
    if (ev & EV_OUT) {
        SFX(SFX_OUT, 0.8f, 1.0f);
        if (!L->quiet) audio_music(false);
        fx_shake(&L->fx, 0.45f, 6.0f);
    }
    if (ev & EV_OVER) SFX(SFX_OVER, 0.8f, 1.0f);
}

/* Per-frame animation state (wall-clock dt; doesn't touch the sim). */
static void look_update(Look *L, const Sim *s, double dt) {
    const Player *p = &s->p;
    L->time += dt;
    fx_update(&L->fx, dt);
    L->squash *= exp(-dt * 14.0);
    if (p->grounded) L->run_phase += fabs(p->vx) * dt * 0.9;
    L->blink -= dt;
    if (L->blink < -0.12) L->blink = 2.0 + fmod(L->time * 7.3, 2.5);
    if (p->spinning && !s->dead && fmod(L->time, 0.03) < dt)
        fx_trail(&L->fx, feet_cx(p), p->y - PLAYER_H / 2.0);
}

static Pose make_pose(const Look *L, const Player *p, const Player *prev, double alpha) {
    Pose q;
    q.x = lerp(prev->x, p->x, alpha);
    q.y = lerp(prev->y, p->y, alpha);
    q.angle = (p->spinning && prev->spinning) ? lerp(prev->spin_angle, p->spin_angle, alpha) : p->spin_angle;
    q.flip = p->facing < 0;
    q.who = L->who;
    if (!p->grounded) q.frame = p->vy < 0 ? FR_JUMP : FR_FALL;
    else if (fabs(p->vx) > 0.5) q.frame = FR_RUN0 + ((int)L->run_phase) % 4;
    else q.frame = L->blink < 0 ? FR_BLINK : FR_IDLE;
    q.sx = (float)(1 + L->squash);
    q.sy = (float)(1 - L->squash);
    return q;
}

static void render_world(SDL_Renderer *r, const Art *art, const Look *L, const Sim *s, const Player *prev,
                         double prev_view, double alpha) {
    float dx, dy;
    fx_offset(&L->fx, L->time, &dx, &dy);
    double cam = art_snap(lerp(prev_view, s->view_top, alpha) - dy);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    color(r, 0, 0, 0, 255);
    SDL_RenderClear(r);
    SDL_Rect vp = {(int)lroundf(dx), 0, VIEW_W, VIEW_H};
    SDL_SetRenderViewport(r, &vp);
    art_draw_sky(r, art, cam, L->time);
    art_draw_walls(r, art, cam, L->time);
    art_draw_floors(r, art, s, cam);
    fx_draw(r, &L->fx, art, cam);
    Pose q = make_pose(L, &s->p, prev, alpha);
    art_draw_player(r, art, &q, cam);
    SDL_SetRenderViewport(r, NULL);
}

/* Every run, played or replayed, starts exactly like this. */
static void start_sim(Sim *s, uint32_t seed, bool hold_to_jump) {
    sim_init(s, seed);
    s->hold_to_jump = hold_to_jump;
    s->p.jump_latched = true;           /* the key that started the run doesn't also jump */
}

/* ---------------------------------------------------------------- game states */

enum { ST_TITLE, ST_SCORES, ST_PLAY, ST_PAUSE, ST_OVER, ST_REPLAY };

enum {                                  /* menu lines */
    M_PLAY, M_CHARACTER, M_WATCH_BEST, M_SCORES, M_JUMP_MODE, M_SOUND, M_QUIT,
    M_RESUME, M_RESTART, M_TITLE, M_AGAIN, M_WATCH_LAST,
};

typedef struct {
    int state, scores_back, replay_back;
    Sim sim;
    Player prev;
    double prev_view;
    Look look;
    Menu menu;

    Scores scores;
    int rank;                   /* this run's place on the table, -1 if none */
    Uint64 over_at;
    Sim over_sim;               /* the finished run, restored after watching its replay */

    bool hold_to_jump;
    int character;              /* CHAR_* */
    Replay rec;                 /* the run being played */
    Replay last;                /* the last finished run */
    Replay best;                /* the best run saved on disk */

    const Replay *rp;           /* playback (replay viewer and the title's demo) */
    int rp_pos;
    bool rp_fast;
    Uint64 rp_end;              /* when the playback's sim ended, 0 while running */
} Game;

static void reset_view(Game *g) {
    g->prev = g->sim.p;
    g->prev_view = g->sim.view_top;
    look_reset(&g->look);
    g->look.who = g->character;
}

static void save_settings(const Game *g) {
    char *path = save_path("settings.txt");
    Settings st = {g->character, g->hold_to_jump, audio_muted()};
    settings_save(&st, path);
    free(path);
}

static void build_menu(Game *g) {
    Menu *m = &g->menu;
    int keep = m->sel;
    menu_clear(m);
    switch (g->state) {
    case ST_TITLE:
        menu_add(m, M_PLAY, true, "PLAY");
        {
            char label[32];
            snprintf(label, sizeof label, "CLIMBER: < %s >", art_char_name(g->character));
            menu_add(m, M_CHARACTER, true, label);
        }
        menu_add(m, M_WATCH_BEST, g->best.n > 0, "WATCH BEST RUN");
        menu_add(m, M_SCORES, true, "HIGH SCORES");
        menu_add(m, M_JUMP_MODE, true, g->hold_to_jump ? "JUMP: HOLD TO REPEAT" : "JUMP: TAP");
        menu_add(m, M_SOUND, true, audio_muted() ? "SOUND: OFF" : "SOUND: ON");
        menu_add(m, M_QUIT, true, "QUIT");
        break;
    case ST_PAUSE:
        menu_add(m, M_RESUME, true, "RESUME");
        menu_add(m, M_RESTART, true, "RESTART");
        menu_add(m, M_SOUND, true, audio_muted() ? "SOUND: OFF" : "SOUND: ON");
        menu_add(m, M_TITLE, true, "QUIT TO TITLE");
        break;
    case ST_OVER:
        menu_add(m, M_AGAIN, true, "CLIMB AGAIN");
        menu_add(m, M_WATCH_LAST, g->last.n > 0, "WATCH REPLAY");
        menu_add(m, M_SCORES, true, "HIGH SCORES");
        menu_add(m, M_TITLE, true, "TITLE");
        break;
    default: break;
    }
    m->sel = keep < m->n ? keep : 0;
    if (m->n && !m->enabled[m->sel]) menu_move(m, 1);
}

static void enter(Game *g, int state) {
    g->state = state;
    g->menu.sel = 0;
    build_menu(g);
}

static void begin_playback(Game *g, const Replay *r, bool quiet) {
    g->rp = r;
    g->rp_pos = 0;
    g->rp_fast = false;
    g->rp_end = 0;
    if (r && r->n) start_sim(&g->sim, r->seed, r->hold_to_jump);
    else start_sim(&g->sim, 1, false);
    reset_view(g);
    g->look.quiet = quiet;
    audio_music(true);
}

static void go_title(Game *g) {
    begin_playback(g, g->best.n ? &g->best : NULL, true);   /* the best run plays behind the menu */
    enter(g, ST_TITLE);
}

static void start_play(Game *g) {
    uint32_t seed = (uint32_t)SDL_GetTicksNS() ^ (uint32_t)time(NULL);
    seed |= 1u;
    start_sim(&g->sim, seed, g->hold_to_jump);
    replay_start(&g->rec, seed, g->hold_to_jump);
    reset_view(g);
    g->look.quiet = false;
    g->rank = -1;
    g->over_at = 0;
    audio_music(true);
    enter(g, ST_PLAY);
}

static void watch(Game *g, const Replay *r, int back) {
    g->replay_back = back;
    begin_playback(g, r, false);
    enter(g, ST_REPLAY);
}

/* The run just ended: put it on the table, keep its replay. */
static void finish_run(Game *g, Uint64 now) {
    g->over_at = now;
    g->over_sim = g->sim;
    g->rec.score = sim_score(&g->sim);
    replay_copy(&g->last, &g->rec);
    ScoreEntry e = {g->rec.score, g->sim.p.best_floor, g->sim.p.best_combo, (int64_t)time(NULL)};
    g->rank = scores_insert(&g->scores, e);
    if (g->rank >= 0) {
        char *path = save_path("scores.txt");
        scores_save(&g->scores, path);
        free(path);
    }
    if (g->rank == 0 || g->best.n == 0 || g->rec.score > g->best.score) {
        replay_copy(&g->best, &g->rec);
        char *path = save_path("best.rep");
        replay_save(&g->best, path);
        free(path);
    }
    enter(g, ST_OVER);
}

static void back_to_over(Game *g) {
    g->sim = g->over_sim;
    reset_view(g);
    audio_music(false);
    enter(g, ST_OVER);
}

static void draw_frame(SDL_Renderer *r, const Art *art, const Game *g, double alpha, bool debug,
                       bool pad, Uint64 now) {
    render_world(r, art, &g->look, &g->sim, &g->prev, g->prev_view, alpha);
    double t = g->look.time;
    int top = g->scores.n ? g->scores.e[0].score : 0;
    switch (g->state) {
    case ST_TITLE: draw_title(r, &g->menu, t, pad); break;
    case ST_SCORES: draw_scores(r, &g->scores, g->scores_back == ST_OVER ? g->rank : -1, t); break;
    case ST_PLAY: draw_hud(r, &g->sim, debug); break;
    case ST_PAUSE: draw_hud(r, &g->sim, false); draw_pause(r, &g->menu, t); break;
    case ST_OVER:
        draw_game_over(r, &g->sim, top, g->rank, now - g->over_at >= OVER_MENU_NS ? &g->menu : NULL, t);
        break;
    case ST_REPLAY: draw_replay_hud(r, &g->sim, g->rp_fast, t); break;
    }
}

/* ---------------------------------------------------------------- self-test */

static int fails;

static void check(bool ok, const char *what, double got) {
    printf("%s  %-50s got %.4f\n", ok ? "PASS" : "FAIL", what, got);
    if (!ok) fails++;
}

/* Run for run_ticks holding dir, jump once, and return the jump's height in px. */
static double jump_apex(Sim *s, int run_ticks, uint8_t dir) {
    for (int t = 0; t < run_ticks; t++) sim_step(s, dir);
    double start = s->p.y;
    sim_step(s, dir | IN_JUMP);
    double top = s->p.y;
    for (int t = 0; t < 400 && !s->p.grounded; t++) {
        sim_step(s, dir);
        if (s->p.y < top) top = s->p.y;
    }
    return start - top;
}

static void stand(Sim *s, int floor_n, int ticks) {
    for (int i = 0; i < ticks; i++) {
        s->p.grounded = true;
        s->p.ground_floor = floor_n;
        sim_update_combo(s);
    }
}

static void hang(Sim *s, int ticks) {
    for (int i = 0; i < ticks; i++) {
        s->p.grounded = false;
        sim_update_combo(s);
    }
}

/* Step while pinning the view so the player stays mid-screen (no catch-up, no death). */
static void step_pinned(Sim *s, int ticks) {
    for (int i = 0; i < ticks; i++) {
        s->view_top = s->p.y - 300;
        sim_step(s, 0);
    }
}

static int selftest(void) {
    static Sim s;
    double h;

    puts("-- movement");
    sim_init(&s, 1);
    h = jump_apex(&s, 0, 0);
    check(fabs(h - 96.0) < 1e-6, "standing jump height = 96 px (1.2 floors)", h);

    sim_init(&s, 1);
    s.p.x = WALL_LEFT;
    h = jump_apex(&s, 45, IN_RIGHT);
    check(fabs(s.p.last_jump_vy + 24.6) < 1e-6, "full-speed jump power = -24.6", s.p.last_jump_vy);
    check(fabs(h - 390.6) < 1e-6, "full-speed jump height = 390.6 px (4.9 floors)", h);

    sim_init(&s, 1);
    s.p.x = WALL_LEFT;                      /* room to run without hitting a wall */
    for (int t = 0; t < 40; t++) sim_step(&s, IN_RIGHT);
    check(fabs(s.p.vx - SPEED_CAP) < 1e-6, "top speed reached after 40 ticks (0.8 s)", s.p.vx);

    sim_init(&s, 1);
    s.p.vx = 10;
    sim_step(&s, IN_LEFT);
    check(fabs(s.p.vx - 6.7) < 1e-9, "turning: 10 -> 10*0.7 - 0.3 = 6.7", s.p.vx);

    sim_init(&s, 1);
    s.p.vx = 10;
    sim_step(&s, 0);
    check(fabs(s.p.vx - 9.0) < 1e-9, "friction: 10 -> 9", s.p.vx);

    sim_init(&s, 1);
    s.p.x = 90;
    s.p.vx = -12;
    sim_step(&s, 0);
    check(fabs(s.p.vx - 9.72) < 1e-9 && s.p.x == WALL_LEFT, "wall bounce: -10.8 -> +9.72", s.p.vx);

    sim_init(&s, 1);
    for (int t = 0; t < 300; t++) sim_step(&s, IN_JUMP);
    check(s.p.jumps == 1, "holding jump jumps once (must release)", s.p.jumps);
    sim_init(&s, 1);
    s.hold_to_jump = true;
    for (int t = 0; t < 300; t++) sim_step(&s, IN_JUMP);
    check(s.p.jumps > 1, "hold-to-jump option repeats", s.p.jumps);

    puts("-- platforms and edges");
    {
        bool full_ok = true, shape_ok = true, gap_ok = true;
        double early_px = 0, late_px = 0;
        int early_n = 0, late_n = 0;
        for (uint32_t seed = 1; seed <= 200; seed++) {
            sim_init(&s, seed);
            for (int n = 0; n < NUM_FLOORS; n++) {
                const Platform *pl = &s.floors[n];
                bool full = n == 0 || (n % 50 == 0 && n <= 1000) || n % 500 == 0;
                if (full) { full_ok &= pl->x0 == FIELD_LEFT && pl->x1 == FIELD_RIGHT; continue; }
                full_ok &= !(pl->x0 == FIELD_LEFT && pl->x1 == FIELD_RIGHT);
                int left = (int)(pl->x0 / TILE), w = (int)(pl->x1 / TILE) - left - 1;
                double target = fmax(96.0, 240.0 - n * 0.12);
                int cols = w + 1, lo = (int)floor((target - 45) / TILE + 0.5), hi = (int)floor((target + 45) / TILE + 0.5);
                if (lo < 5) lo = 5;
                shape_ok &= pl->x0 == left * TILE && cols >= lo && cols <= hi && left >= 5 && left + w <= 34;
                if (n < 100) early_px += pl->x1 - pl->x0, early_n++;
                if (n >= 1100 && n < 1200) late_px += pl->x1 - pl->x0, late_n++;
                const Platform *b = &s.floors[n - 1];
                double gap = fmax(pl->x0 - b->x1, b->x0 - pl->x1);
                gap_ok &= gap <= sim_max_gap(n) + 1e-9;
            }
        }
        check(full_ok, "full floors every 50 up to 1000, then every 500", 0);
        check(shape_ok, "platform widths shrink slowly within 45 px of the target", 0);
        check(early_px / early_n > 220 && late_px / late_n < 120, "platforms ~235 px wide at the bottom, ~100 px by floor 1100",
              early_px / early_n);
        check(gap_ok, "each platform within the allowed gap of the one below", 0);
        check(sim_max_gap(0) < 30 && sim_max_gap(1000) == GAP_MAX, "the gap starts small and grows with height", sim_max_gap(100));

        sim_init(&s, 3);
        int wide = 0;
        for (int n = 1; n < 40; n++) if (s.floors[n].x1 - s.floors[n].x0 > 7 * TILE) wide++;
        check(wide > 10, "low floors are often wider than the minimum", wide);

        /* The widest gap is crossable from the narrowest platform (7 tiles), steering in the air. */
        sim_init(&s, 1);
        s.floors[1].x0 = 160; s.floors[1].x1 = 160 + 7 * TILE;
        s.floors[2].x0 = s.floors[1].x1 + GAP_MAX; s.floors[2].x1 = s.floors[2].x0 + 7 * TILE;
        s.p.y = -FLOOR_SPACING; s.p.ground_floor = 1; s.p.x = 160 - FOOT_HALF + 1; s.p.vx = 0;
        bool jumped = false;
        for (int t = 0; t < 200; t++) {
            s.view_top = s.p.y - 300;
            bool go = !jumped && s.p.x - FOOT_HALF > s.floors[1].x1 - 4;
            uint8_t steer = jumped && s.p.x > (s.floors[2].x0 + s.floors[2].x1) / 2 ? IN_LEFT : IN_RIGHT;
            sim_step(&s, steer | (go ? IN_JUMP : 0));
            jumped |= go;
            if (jumped && s.p.grounded) break;
        }
        check(s.p.grounded && s.p.ground_floor == 2, "the widest gap is crossable from a narrow platform", s.p.ground_floor);

        /* Forgiving jumps: a tap a few ticks before landing still jumps; one much earlier doesn't. */
        for (int early = 3; early <= 12; early += 9) {
            sim_init(&s, 1);
            sim_step(&s, IN_JUMP);
            sim_step(&s, 0);
            int land = 0;
            Sim probe = s;
            while (!probe.p.grounded) { sim_step(&probe, 0); land++; }
            for (int t = 0; t < land - early; t++) sim_step(&s, 0);
            sim_step(&s, IN_JUMP);
            for (int t = 0; t < early + 3; t++) sim_step(&s, 0);
            if (early == 3) check(s.p.jumps == 2, "tap 3 ticks before landing still jumps", s.p.jumps);
            else check(s.p.jumps == 1, "tap 12 ticks before landing is ignored", s.p.jumps);
        }
        for (int late = 2; late <= 8; late += 6) {
            sim_init(&s, 1);
            s.floors[1].x0 = 300; s.floors[1].x1 = 400;
            s.p.y = -FLOOR_SPACING; s.p.ground_floor = 1; s.p.x = 380; s.p.vx = 4;
            s.view_top = s.p.y - 300;
            int t = 0;
            while (s.p.grounded && t < 100) { sim_step(&s, IN_RIGHT); t++; }
            for (int k = 1; k < late; k++) sim_step(&s, IN_RIGHT);
            sim_step(&s, IN_RIGHT | IN_JUMP);
            if (late == 2) check(s.p.jumps == 1 && s.p.vy < 0, "jump just after leaving an edge counts", s.p.jumps);
            else check(s.p.jumps == 0, "jump long after leaving an edge doesn't", s.p.jumps);
        }

        Platform pl = {160, 272};
        sim_init(&s, 1);
        s.floors[1] = pl;
        s.p.y = -FLOOR_SPACING; s.p.ground_floor = 1; s.p.vx = 0;
        s.p.x = pl.x0 - FOOT_HALF;      /* right foot exactly on the first pixel */
        s.view_top = s.p.y - 300;
        sim_step(&s, 0);
        check(s.p.grounded, "standing with one foot on the edge holds", s.p.x);
        s.p.x = pl.x0 - FOOT_HALF - 0.5;
        sim_step(&s, 0);
        check(!s.p.grounded, "a foot past the edge falls", s.p.x);
    }

    puts("-- combos and score");
    sim_init(&s, 1);
    stand(&s, 0, 1);
    hang(&s, 10); stand(&s, 3, 1);
    hang(&s, 10); stand(&s, 6, 1);
    hang(&s, 10); stand(&s, 9, 1);
    check(s.p.combo_floors == 9 && s.p.combo_jumps == 3, "combo builds to 9 floors / 3 jumps", s.p.combo_floors);
    stand(&s, 9, 120);
    check(s.p.combo_points == 81, "finished combo scores 9^2 = 81", s.p.combo_points);
    check(sim_score(&s) == 171, "score = 10*9 + 81 = 171", sim_score(&s));
    check(s.p.praise_tier == 1, "9-floor combo gets tier 1", s.p.praise_tier);

    hang(&s, 10); stand(&s, 12, 1); stand(&s, 12, 120);
    check(s.p.combo_points == 81, "single multi-floor jump scores nothing", s.p.combo_points);

    hang(&s, 10); stand(&s, 15, 1);
    hang(&s, 10); stand(&s, 17, 1);
    hang(&s, 10); stand(&s, 18, 1);         /* one floor up: combo ends next tick */
    stand(&s, 18, 1);
    check(s.p.combo_points == 81 + 25, "1-floor step ends the 5-floor combo", s.p.combo_points);

    hang(&s, 10); stand(&s, 21, 1);
    hang(&s, 10); stand(&s, 24, 1);
    stand(&s, 24, 99);
    check(s.p.combo_points == 106 && s.p.combo_timer == 1, "combo still alive at 99 ticks", s.p.combo_timer);
    stand(&s, 24, 1);
    check(s.p.combo_points == 106 + 36, "combo times out at 100 ticks (2 s)", s.p.combo_points);

    static const int tf[][2] = {{6, 0}, {7, 1}, {14, 1}, {15, 2}, {49, 4}, {50, 5}, {199, 8}, {200, 9}};
    bool ok = true;
    for (unsigned i = 0; i < sizeof tf / sizeof tf[0]; i++)
        ok &= sim_praise_tier(tf[i][0]) == tf[i][1];
    check(ok, "praise tier thresholds", 0);

    puts("-- scrolling and falling");
    static const int cu[][2] = {{170, 0}, {159, 1}, {139, 2}, {119, 3}, {99, 4},
                                {79, 5}, {59, 6}, {39, 8}, {19, 10}, {-1, 13}};
    ok = true;
    for (unsigned i = 0; i < sizeof cu / sizeof cu[0]; i++)
        ok &= sim_catchup_px(cu[i][0]) == cu[i][1];
    check(ok, "catch-up 1..13 px as feet near the top", 0);

    sim_init(&s, 1);
    s.pace = 3;
    double v0 = s.view_top;
    for (int t = 0; t < 10; t++) sim_step(&s, 0);
    check(s.view_top == v0, "no creeping before the view rose 100 px", v0 - s.view_top);

    sim_init(&s, 1);
    s.scrolled = SCROLL_START_PX + 1;
    sim_step(&s, 0);
    v0 = s.view_top;
    for (int t = 0; t < 20; t++) sim_step(&s, 0);
    check(s.pace == 0 && v0 - s.view_top == 10, "pace 0 creeps 1 px every other tick", v0 - s.view_top);

    sim_init(&s, 1);
    s.scrolled = 200;
    s.pace = 3;
    v0 = s.view_top;
    for (int t = 0; t < 10; t++) sim_step(&s, 0);
    check(v0 - s.view_top == 30, "pace 3 creeps 3 px per tick", v0 - s.view_top);

    sim_init(&s, 1);
    step_pinned(&s, PACE_TICKS);
    check(s.pace == -1, "pace unchanged at 30.00 s", s.pace);
    step_pinned(&s, 1);
    check(s.pace == 0 && s.faster_timer > 0, "pace rises after 30 s, FASTER! shows", s.pace);
    step_pinned(&s, PACE_TICKS * 5);
    check(s.pace == MAX_PACE, "pace reaches 5 after 3 min", s.pace);
    step_pinned(&s, PACE_TICKS * 2);
    check(s.pace == MAX_PACE, "pace stays capped at 5", s.pace);

    sim_init(&s, 1);
    s.p.combo_timer = 50;
    s.p.combo_floors = 9;
    s.p.combo_jumps = 3;
    s.view_top -= 200;                      /* ground drops below the death line */
    sim_step(&s, 0);
    check(s.dead && s.p.combo_timer == 0 && s.p.combo_points == 0, "falling off loses the running combo", s.dead);
    int jumps = s.p.jumps;
    sim_step(&s, IN_JUMP);
    check(s.p.jumps == jumps, "input ignored once out", s.p.jumps);
    int t = 0;
    while (!s.over && t < 500) { sim_step(&s, 0); t++; }
    check(s.over && sim_screen_y(&s) > GAME_OVER_Y, "game over once the fall ends", t);
    uint64_t tick = s.tick;
    sim_step(&s, IN_RIGHT);
    check(s.tick == tick, "nothing moves after game over", (double)s.tick);

    puts("-- art and sound");
    check(art_validate() == 0, "sprite rows are well formed", art_validate());
    ok = audio_build();
    float worst = 0;
    int shortest = 1 << 30;
    for (int i = 0; i < SFX_COUNT; i++) {
        if (audio_peak(i) > worst) worst = audio_peak(i);
        if (audio_len(i) < shortest) shortest = audio_len(i);
    }
    check(ok && shortest > 0, "every sound effect synthesized", shortest);
    check(worst <= 1.0f && worst > 0.1f, "sound effects stay below clipping", worst);
    check(fabs(audio_music_seconds() - 8 * 4 * 60.0 / 132) < 0.05, "music loop = 8 bars at 132 bpm", audio_music_seconds());
    check(audio_music_peak() <= 1.0f && audio_music_peak() > 0.2f, "music level sane", audio_music_peak());

    puts("-- drawing");
    {
        /* A climber standing on a platform must line up with it at every camera position,
           on every screen scale, so nothing slips while the view scrolls. */
        static const float scales[3] = {1.0f, 1.5f, 3.0f};
        bool aligned = true;
        for (int k = 0; k < 3; k++) {
            art_set_scale(scales[k]);
            for (int i = 0; i < 2000; i++) {
                double cam = art_snap(-440 - i * 0.37), feet = -7 * FLOOR_SPACING;
                double plat = art_snap(-7 * FLOOR_SPACING - cam);
                double top = art_snap(feet - cam + SPR_SCALE - SPR_H * SPR_SCALE);
                aligned &= fabs(top + SPR_H * SPR_SCALE - SPR_SCALE - plat) < 1e-9;
            }
        }
        art_set_scale(1.0f);
        check(aligned, "climber and platforms share one pixel grid", 0);
    }

    puts("-- high scores and replays");
    {
        Scores sc;
        memset(&sc, 0, sizeof sc);
        static const int pts[12] = {500, 900, 100, 700, 300, 1100, 200, 800, 600, 400, 1000, 50};
        for (int i = 0; i < 12; i++) scores_insert(&sc, (ScoreEntry){pts[i], i, 0, i});
        bool sorted = sc.n == MAX_SCORES && sc.e[0].score == 1100 && sc.e[9].score == 200;
        for (int i = 1; i < sc.n; i++) sorted &= sc.e[i - 1].score >= sc.e[i].score;
        check(sorted, "table keeps the 10 best, highest first", sc.n);
        check(scores_insert(&sc, (ScoreEntry){150, 0, 0, 0}) == -1, "a score below the table is turned away", 150);
        int rk = scores_insert(&sc, (ScoreEntry){800, 99, 0, 0});
        check(rk == 4 && sc.e[3].floor == 7, "a tie ranks below the older entry", rk);
        check(scores_insert(&sc, (ScoreEntry){0, 0, 0, 0}) == -1, "zero scores are never listed", 0);

        const char *tmp = getenv("TMPDIR");
        char path[1024];
        snprintf(path, sizeof path, "%s/wheelieup-test-scores.txt", tmp ? tmp : "/tmp");
        Scores back;
        bool io = scores_save(&sc, path) && scores_load(&back, path);
        remove(path);
        check(io && back.n == sc.n && memcmp(back.e, sc.e, sizeof sc.e) == 0, "table survives save and load", back.n);
    }
    {
        const char *tmp = getenv("TMPDIR");
        char path[1024];
        snprintf(path, sizeof path, "%s/wheelieup-test-settings.txt", tmp ? tmp : "/tmp");
        Settings out = {CHAR_ROLLER, true, true}, in = {0, false, false};
        bool io = settings_save(&out, path) && settings_load(&in, path);
        remove(path);
        check(io && in.character == CHAR_ROLLER && in.hold_to_jump && in.muted, "settings survive save and load", in.character);
    }
    {
        /* Play a long scripted run with varied input, then replay it from the recording. */
        static Sim a, b;
        Replay rec = {0}, loaded = {0};
        start_sim(&a, 4242, false);
        replay_start(&rec, 4242, false);
        uint32_t x = 99;
        uint8_t in = 0;
        for (int t = 0; t < 6000 && !a.over; t++) {
            if (t % 7 == 0) {
                x ^= x << 13; x ^= x >> 17; x ^= x << 5;
                in = (uint8_t)(x % 8);
                if ((x >> 8) % 3) in = (in & ~IN_LEFT) | IN_RIGHT;     /* drift right, bounce back */
            }
            replay_push(&rec, in);
            sim_step(&a, in);
        }
        rec.score = sim_score(&a);

        const char *tmp = getenv("TMPDIR");
        char path[1024];
        snprintf(path, sizeof path, "%s/wheelieup-test.rep", tmp ? tmp : "/tmp");
        bool io = replay_save(&rec, path) && replay_load(&loaded, path);
        remove(path);
        check(io && loaded.n == rec.n && loaded.seed == rec.seed && loaded.score == rec.score &&
              memcmp(loaded.in, rec.in, (size_t)rec.n) == 0, "replay survives save and load", loaded.n);

        start_sim(&b, loaded.seed, loaded.hold_to_jump);
        for (int t = 0; t < loaded.n; t++) sim_step(&b, loaded.in[t]);
        bool same = b.tick == a.tick && b.p.x == a.p.x && b.p.y == a.p.y && b.p.vx == a.p.vx &&
                    b.p.vy == a.p.vy && b.view_top == a.view_top && b.over == a.over &&
                    sim_score(&b) == sim_score(&a);
        check(same && a.p.jumps > 10, "replaying the inputs reproduces the run exactly", a.p.jumps);
        replay_free(&rec);
        replay_free(&loaded);
    }

    printf("%s (%d failed)\n", fails ? "SELFTEST FAILED" : "SELFTEST OK", fails);
    return fails ? 1 : 0;
}

/* ---------------------------------------------------------------- snapshots and icon */

static SDL_Renderer *offscreen(int w, int h, SDL_Surface **surf, Art *art) {
    *surf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_XRGB8888);
    SDL_Renderer *r = *surf ? SDL_CreateSoftwareRenderer(*surf) : NULL;
    if (r && !art_init(art, r)) {
        SDL_DestroyRenderer(r);
        r = NULL;
    }
    if (!r) fprintf(stderr, "offscreen: %s\n", SDL_GetError());
    return r;
}

static int write_bmp(SDL_Renderer *r, SDL_Surface *surf, Art *art, const char *path) {
    SDL_RenderPresent(r);
    SDL_FlushRenderer(r);
    bool ok = SDL_SaveBMP(surf, path);
    art_free(art);
    SDL_DestroyRenderer(r);
    SDL_DestroySurface(surf);
    if (!ok) {
        fprintf(stderr, "%s: %s\n", path, SDL_GetError());
        return 1;
    }
    printf("wrote %s\n", path);
    return 0;
}

static int save_frame(const Game *g, const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    SDL_Surface *surf;
    static Art art;
    SDL_Renderer *r = offscreen(VIEW_W, VIEW_H, &surf, &art);
    if (!r) return 1;
    draw_frame(r, &art, g, 1.0, false, false, (Uint64)10 * OVER_MENU_NS);
    return write_bmp(r, surf, &art, path);
}

/* Every character's frames, 6x, on a mid-grey card: for checking the pixel art. */
static int sprite_sheet(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/sprites.bmp", dir);
    const int k = 6, pad = 8;
    SDL_Surface *surf;
    static Art art;
    SDL_Renderer *r = offscreen(FR_COUNT * (SPR_W * k + pad) + pad, CHAR_COUNT * (SPR_H * k + pad) + pad, &surf, &art);
    if (!r) return 1;
    color(r, 150, 154, 170, 255);
    SDL_RenderClear(r);
    for (int c = 0; c < CHAR_COUNT; c++)
        for (int f = 0; f < FR_COUNT; f++) {
            float tw, th;
            SDL_GetTextureSize(art.player[c], &tw, &th);
            SDL_FRect src = {f * tw / FR_COUNT, 0, tw / FR_COUNT, th};
            SDL_FRect dst = {(float)(pad + f * (SPR_W * k + pad)), (float)(pad + c * (SPR_H * k + pad)),
                             SPR_W * k, SPR_H * k};
            SDL_RenderTexture(r, art.player[c], &src, &dst);
        }
    return write_bmp(r, surf, &art, path);
}

/* Every platform theme, 3x, on a sky-ish card, with its name: for checking the textures. */
static int theme_sheet(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/themes.bmp", dir);
    SDL_Surface *surf;
    static Art art;
    const int k = 3, cols = 2, rows = (MATERIALS + 1) / 2, cw = 330, ch = 120;
    SDL_Renderer *r = offscreen(cols * cw, rows * ch, &surf, &art);
    if (!r) return 1;
    color(r, 46, 52, 92, 255);
    SDL_RenderClear(r);
    for (int m = 0; m < MATERIALS; m++) {
        float ox = (float)((m % cols) * cw + 21), oy = (float)((m / cols) * ch + 30);   /* whole pixels at 3x */
        SDL_SetRenderScale(r, 1, 1);
        color(r, 255, 255, 255, 255);
        SDL_RenderDebugText(r, ox, oy - 18, art_theme_name(m));
        SDL_SetRenderScale(r, k, k);
        art_draw_platform(r, &art, m, ox / k, ox / k + 96, oy / k, m + 1);
    }
    SDL_SetRenderScale(r, 1, 1);
    return write_bmp(r, surf, &art, path);
}

static void step_shown(Game *g, uint8_t in) {
    g->prev = g->sim.p;
    g->prev_view = g->sim.view_top;
    sim_step(&g->sim, in);
    on_events(&g->look, &g->sim);
    look_update(&g->look, &g->sim, 1.0 / SIM_HZ);
}

static int snapshot(const char *dir) {
    static Game g;
    static const int sample[6][3] = {{2140, 151, 34}, {1675, 122, 24}, {1234, 98, 18},
                                     {980, 80, 14}, {610, 52, 9}, {355, 31, 6}};
    for (int i = 0; i < 6; i++)
        scores_insert(&g.scores, (ScoreEntry){sample[i][0], sample[i][1], sample[i][2], 1796342400 + i * 86400});

    /* Title over the demo run, with the wheelchair climber chosen. */
    g.character = CHAR_ROLLER;
    begin_playback(&g, NULL, true);
    g.look.quiet = true;
    for (int t = 0; t < 40; t++) step_shown(&g, (t / 20) % 2 ? IN_LEFT : IN_RIGHT);
    enter(&g, ST_TITLE);
    if (save_frame(&g, dir, "title.bmp")) return 1;

    /* Mid-run: pace 2 just kicked in, big spinning jump. */
    start_sim(&g.sim, 7, false);
    reset_view(&g);
    g.look.quiet = true;
    g.sim.p.jump_latched = false;
    g.sim.p.x = WALL_LEFT;
    g.sim.scrolled = 500;
    g.sim.pace = 2;
    g.sim.pace_steps = 2;
    for (int t = 0; t < 58; t++) step_shown(&g, IN_RIGHT | (t == 45 ? IN_JUMP : 0));
    g.sim.faster_timer = FASTER_TICKS - 4;
    g.look.fx.shake = 0;
    enter(&g, ST_PLAY);
    if (save_frame(&g, dir, "play.bmp")) return 1;

    /* Where wood gives way to bubblegum: the zone sign and two themes in one view. */
    g.sim.view_top = g.prev_view = -2 * THEME_EVERY * FLOOR_SPACING - 260;
    g.sim.p.y = g.prev.y = g.sim.view_top + 380;
    g.sim.faster_timer = 0;
    if (save_frame(&g, dir, "zone.bmp")) return 1;

    /* Game over after a decent run that made third place. */
    start_sim(&g.sim, 7, false);
    g.sim.p.floor = 37;
    g.sim.p.best_floor = 41;
    g.sim.p.combo_points = 410;
    g.sim.p.best_combo = 14;
    g.sim.view_top -= 200;
    while (!g.sim.over) step_shown(&g, 0);
    look_reset(&g.look);
    g.rank = scores_insert(&g.scores, (ScoreEntry){sim_score(&g.sim), 41, 14, 1796947200});
    g.last.n = 1;
    g.over_at = 0;
    enter(&g, ST_OVER);
    if (save_frame(&g, dir, "over.bmp")) return 1;

    g.scores_back = ST_OVER;
    enter(&g, ST_SCORES);
    if (save_frame(&g, dir, "scores.bmp")) return 1;
    if (theme_sheet(dir)) return 1;
    return sprite_sheet(dir);
}

/* The app icon: the climber mid-leap in front of a glow, on the evening sky. */
static int icon(const char *path) {
    SDL_Surface *surf;
    static Art art;
    SDL_Renderer *r = offscreen(1024, 1024, &surf, &art);
    if (!r) return 1;
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderScale(r, 8, 8);                    /* a 128x128 canvas */
    art_draw_sky(r, &art, -2600, 3.0);
    SDL_SetTextureColorMod(art.glow, 255, 214, 150);
    SDL_SetTextureAlphaMod(art.glow, 200);
    SDL_FRect g = {14, 12, 100, 100};
    SDL_RenderTexture(r, art.glow, NULL, &g);
    static const float sp[5][3] = {{24, 30, 9}, {100, 24, 12}, {108, 84, 8}, {20, 96, 7}, {88, 108, 6}};
    SDL_SetTextureColorMod(art.spark, 255, 240, 200);
    SDL_SetTextureAlphaMod(art.spark, 255);
    for (int i = 0; i < 5; i++) {
        SDL_FRect d = {sp[i][0] - sp[i][2] / 2, sp[i][1] - sp[i][2] / 2, sp[i][2], sp[i][2]};
        SDL_RenderTexture(r, art.spark, NULL, &d);
    }
    SDL_SetRenderScale(r, 16, 16);                  /* the climber twice as big: 64x64 canvas */
    Pose q = {32, 54, -12, FR_JUMP, false, 1, 1, CHAR_MINTY};
    art_draw_player(r, &art, &q, 0);
    SDL_SetRenderScale(r, 1, 1);
    return write_bmp(r, surf, &art, path);
}

/* ---------------------------------------------------------------- input */

enum { A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_OK, A_BACK, A_PAUSE, A_RESTART, A_DEBUG, A_MUTE };

static int key_action(SDL_Scancode k, bool *jump) {
    switch (k) {
    case SDL_SCANCODE_UP: case SDL_SCANCODE_W: *jump = true; return A_UP;
    case SDL_SCANCODE_SPACE: *jump = true; return A_OK;
    case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: return A_DOWN;
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: return A_LEFT;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: return A_RIGHT;
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return A_OK;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: return A_BACK;
    case SDL_SCANCODE_P: return A_PAUSE;
    case SDL_SCANCODE_R: return A_RESTART;
    case SDL_SCANCODE_TAB: return A_DEBUG;
    case SDL_SCANCODE_M: return A_MUTE;
    default: return A_NONE;
    }
}

static int pad_action(int button, bool *jump) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: *jump = true; return A_OK;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: *jump = true; return A_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return A_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return A_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return A_RIGHT;
    case SDL_GAMEPAD_BUTTON_EAST: return A_BACK;
    case SDL_GAMEPAD_BUTTON_START: return A_PAUSE;
    case SDL_GAMEPAD_BUTTON_BACK: return A_BACK;
    default: return A_NONE;
    }
}

#define STICK_RUN 0.35f                 /* stick deflection that counts as holding left/right */
#define STICK_MENU 0.6f

static uint8_t held_input(const bool *k, SDL_Gamepad *pad) {
    uint8_t in = 0;
    if (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A]) in |= IN_LEFT;
    if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D]) in |= IN_RIGHT;
    if (k[SDL_SCANCODE_SPACE] || k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W]) in |= IN_JUMP;
    if (pad) {
        float x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || x < -STICK_RUN) in |= IN_LEFT;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || x > STICK_RUN) in |= IN_RIGHT;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH) ||
            SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP)) in |= IN_JUMP;
    }
    return in;
}

/* ---------------------------------------------------------------- play */

typedef struct {
    bool running, debug, jump_pressed;
} Flags;

static void do_menu(Game *g, int id, int dir, Flags *f) {
    switch (id) {
    case M_PLAY: case M_AGAIN: case M_RESTART: start_play(g); break;
    case M_WATCH_BEST: if (g->best.n) watch(g, &g->best, ST_TITLE); break;
    case M_WATCH_LAST: if (g->last.n) watch(g, &g->last, ST_OVER); break;
    case M_SCORES: g->scores_back = g->state; enter(g, ST_SCORES); break;
    case M_CHARACTER:
        g->character = (g->character + dir + CHAR_COUNT) % CHAR_COUNT;
        g->look.who = g->character;
        build_menu(g);
        save_settings(g);
        break;
    case M_JUMP_MODE: g->hold_to_jump = !g->hold_to_jump; build_menu(g); save_settings(g); break;
    case M_SOUND: audio_toggle_mute(); build_menu(g); save_settings(g); break;
    case M_RESUME:
        g->sim.p.jump_latched = true;   /* release jump before the next one */
        audio_music(true);
        enter(g, ST_PLAY);
        break;
    case M_TITLE: go_title(g); break;
    case M_QUIT: f->running = false; break;
    }
}

static void pause_game(Game *g) {
    audio_music(false);
    enter(g, ST_PAUSE);
}

static void act(Game *g, int a, bool jump, Flags *f, Uint64 now) {
    if (a == A_MUTE) { audio_toggle_mute(); build_menu(g); save_settings(g); return; }
    if (a == A_DEBUG) { f->debug = !f->debug; return; }
    switch (g->state) {
    case ST_PLAY:
        if (jump) f->jump_pressed = true;           /* catch taps shorter than a tick */
        if (a == A_BACK || a == A_PAUSE) pause_game(g);
        if (a == A_RESTART) start_play(g);
        break;
    case ST_REPLAY:
        if (a == A_OK) g->rp_fast = !g->rp_fast;
        if (a == A_BACK || a == A_PAUSE) {
            if (g->replay_back == ST_OVER) back_to_over(g);
            else go_title(g);
        }
        break;
    case ST_SCORES:
        if (a == A_OK || a == A_BACK) {
            if (g->scores_back == ST_OVER) enter(g, ST_OVER), g->menu.sel = 2;
            else enter(g, ST_TITLE), g->menu.sel = 2;
        }
        break;
    case ST_OVER:
        if (now - g->over_at < OVER_MENU_NS) break;
        if (a == A_BACK) { go_title(g); break; }
        /* fall through: the menu */
    case ST_TITLE:
    case ST_PAUSE:
        if (a == A_UP) menu_move(&g->menu, -1);
        else if (a == A_DOWN) menu_move(&g->menu, 1);
        else if ((a == A_LEFT || a == A_RIGHT) &&
                 (menu_id(&g->menu) == M_JUMP_MODE || menu_id(&g->menu) == M_SOUND ||
                  menu_id(&g->menu) == M_CHARACTER))
            do_menu(g, menu_id(&g->menu), a == A_LEFT ? -1 : 1, f);
        else if (a == A_OK) do_menu(g, menu_id(&g->menu), 1, f);
        else if (a == A_BACK && g->state == ST_TITLE) f->running = false;
        else if ((a == A_BACK || a == A_PAUSE) && g->state == ST_PAUSE) do_menu(g, M_RESUME, 1, f);
        else if (a == A_RESTART && g->state == ST_PAUSE) start_play(g);
        break;
    }
}

static void load_saves(Game *g) {
    char *path = save_path("scores.txt");
    if (!scores_load(&g->scores, path)) {
        /* first launch after the score table arrived: keep the old single best score */
        char *old = save_path("best.txt");
        FILE *f = old ? fopen(old, "r") : NULL;
        int best = 0;
        if (f) {
            if (fscanf(f, "%d", &best) == 1 && best > 0) {
                scores_insert(&g->scores, (ScoreEntry){best, 0, 0, 0});
                scores_save(&g->scores, path);
            }
            fclose(f);
        }
        free(old);
    }
    free(path);
    path = save_path("best.rep");
    if (!replay_load(&g->best, path)) g->best.n = 0;
    free(path);
    path = save_path("settings.txt");
    Settings st = {CHAR_ROLLER, false, false};   /* ROLLER unless you picked another */
    settings_load(&st, path);
    free(path);
    g->character = st.character >= 0 && st.character < CHAR_COUNT ? st.character : CHAR_ROLLER;
    g->hold_to_jump = st.hold_to_jump;
    if (st.muted != audio_muted()) audio_toggle_mute();
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--selftest") == 0) return selftest();
    if (argc > 2 && strcmp(argv[1], "--snapshot") == 0) return snapshot(argv[2]);
    if (argc > 2 && strcmp(argv[1], "--icon") == 0) return icon(argv[2]);

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    SDL_Window *win = NULL;
    SDL_Renderer *ren = NULL;
    if (!SDL_CreateWindowAndRenderer("Wheelie Up", 960, 720,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY,
                                     &win, &ren)) {
        SDL_Log("window failed: %s", SDL_GetError());
        return 1;
    }
    SDL_SetRenderLogicalPresentation(ren, VIEW_W, VIEW_H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(ren, 1);

    static Art art;
    if (!art_init(&art, ren)) {
        SDL_Log("art failed: %s", SDL_GetError());
        return 1;
    }
    audio_open();                       /* no device is fine: the game runs silent */

    static Game g;
    load_saves(&g);
    go_title(&g);

    SDL_Gamepad *pad = NULL;
    int stick_x = 0, stick_y = 0;       /* menu navigation by stick: last direction sent */
    Flags f = {true, false, false};
    Uint64 last = SDL_GetTicksNS(), acc = 0;
    while (f.running) {
        Uint64 now = SDL_GetTicksNS();
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            bool jump = false;
            int a = A_NONE;
            switch (e.type) {
            case SDL_EVENT_QUIT: f.running = false; break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                if (g.state == ST_PLAY) pause_game(&g);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (!e.key.repeat || e.key.scancode == SDL_SCANCODE_UP || e.key.scancode == SDL_SCANCODE_DOWN)
                    a = key_action(e.key.scancode, &jump);
                if (e.key.repeat) jump = false;
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                if (!pad) pad = SDL_OpenGamepad(e.gdevice.which);
                build_menu(&g);
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (pad && SDL_GetGamepadID(pad) == e.gdevice.which) {
                    SDL_CloseGamepad(pad);
                    pad = NULL;
                    if (g.state == ST_PLAY) pause_game(&g);
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                a = pad_action(e.gbutton.button, &jump);
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
                float v = e.gaxis.value / 32767.0f;
                int *st = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY ? &stick_y
                        : e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX ? &stick_x : NULL;
                if (!st) break;
                int d = v > STICK_MENU ? 1 : v < -STICK_MENU ? -1 : 0;
                if (fabsf(v) < STICK_MENU * 0.6f) *st = 0;
                else if (d && d != *st && g.state != ST_PLAY) {
                    *st = d;
                    if (st == &stick_y) a = d > 0 ? A_DOWN : A_UP;
                    else a = d > 0 ? A_RIGHT : A_LEFT;
                }
                break;
            }
            default: break;
            }
            if (a != A_NONE) act(&g, a, jump, &f, now);
        }

        Uint64 frame_ns = now - last;
        acc += frame_ns;
        last = now;
        if (acc > 250000000ull) acc = 250000000ull;  /* don't spiral after a stall */

        const bool *keys = SDL_GetKeyboardState(NULL);
        bool advancing = g.state == ST_PLAY || g.state == ST_REPLAY || g.state == ST_TITLE ||
                         g.state == ST_SCORES || g.state == ST_OVER;
        while (acc >= STEP_NS) {
            acc -= STEP_NS;
            if (!advancing) continue;
            int steps = g.state == ST_REPLAY && g.rp_fast ? FAST_FORWARD : 1;
            for (int k = 0; k < steps; k++) {
                g.prev = g.sim.p;
                g.prev_view = g.sim.view_top;
                uint8_t in = 0;
                if (g.state == ST_PLAY) {
                    in = held_input(keys, pad) | (f.jump_pressed ? IN_JUMP : 0);
                    replay_push(&g.rec, in);
                } else if (g.state != ST_OVER && g.rp && g.rp_pos < g.rp->n) {
                    in = g.rp->in[g.rp_pos++];
                }
                sim_step(&g.sim, in);
                on_events(&g.look, &g.sim);
                f.jump_pressed = false;
            }
        }
        if (!advancing) acc = 0;

        if (g.state == ST_PLAY && g.sim.over) finish_run(&g, now);
        bool demo = g.state == ST_TITLE || (g.state == ST_SCORES && g.scores_back == ST_TITLE);
        if ((demo || g.state == ST_REPLAY) && g.sim.over) {
            if (!g.rp_end) g.rp_end = now;
            if (now - g.rp_end >= REPLAY_END_NS) {
                if (g.state == ST_REPLAY) {
                    if (g.replay_back == ST_OVER) back_to_over(&g);
                    else go_title(&g);
                } else {
                    int st = g.state, sel = g.menu.sel;
                    begin_playback(&g, g.rp, true);         /* loop the demo */
                    g.state = st;
                    g.menu.sel = sel;
                }
            }
        }

        audio_update(g.sim.pace);
        look_update(&g.look, &g.sim, fmin(frame_ns / 1e9, 0.1));
        int ow = VIEW_W, oh = VIEW_H;
        SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
        art_set_scale(fminf((float)ow / VIEW_W, (float)oh / VIEW_H));
        draw_frame(ren, &art, &g, advancing ? (double)acc / STEP_NS : 1.0, f.debug, pad != NULL, now);
        SDL_RenderPresent(ren);
    }

    if (pad) SDL_CloseGamepad(pad);
    audio_close();
    art_free(&art);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
