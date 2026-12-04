#include "sim.h"

#include <math.h>
#include <string.h>

/* ---- random (xorshift32, deterministic per seed) ---- */

static uint32_t rng_next(uint32_t *st) {
    uint32_t x = *st;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *st = x;
}

static double rng_unit(uint32_t *st) {
    return (rng_next(st) >> 8) * (1.0 / 16777216.0);
}

/* ---- tower layout: platforms narrow slowly as you climb ---- */

static int rng_int(uint32_t *st, int n) { return n > 1 ? (int)(rng_unit(st) * n) : 0; }

/* Layout:
   - full-width floors at every 50th floor up to 1000, then every 500th;
   - otherwise a platform `w` tiles wide (plus its last tile) starting at a column within 5..34-w,
     near enough to the floor below to reach (see generate_floors). */
static bool full_floor(int n) { return n == 0 || (n % REST_FLOOR_EVERY == 0 && n <= 1000) || n % 500 == 0; }

double sim_max_gap(int n) {
    double g = GAP_START + GAP_GROWTH * n;
    return g < GAP_MAX ? g : GAP_MAX;
}

static void generate_floors(Sim *s) {
    for (int n = 0; n < NUM_FLOORS; n++) {
        Platform *pl = &s->floors[n];
        if (full_floor(n)) {
            pl->x0 = FIELD_LEFT;
            pl->x1 = FIELD_RIGHT;
            continue;
        }
        /* Width: about 240 px at the bottom, losing 0.12 px a
           floor down to 96 px by floor 1200, give or take 45 px; at least 5 tiles. */
        double px = 240.0 - n * 0.12;
        if (px < 96.0) px = 96.0;
        px += (rng_unit(&s->rng) - 0.5) * 90.0;
        int cols = (int)floor(px / TILE + 0.5);
        if (cols < 5) cols = 5;
        if (cols > 30) cols = 30;
        int w = cols - 1;                       /* columns after the first */
        /* Start easy: the platform stays within sim_max_gap() of the floor below, a gap
           that widens as you climb until any column is possible. */
        const Platform *below = &s->floors[n - 1];
        double gap = sim_max_gap(n);
        int lo = (int)ceil((below->x0 - gap) / TILE) - (w + 1), hi = (int)floor((below->x1 + gap) / TILE);
        if (lo < 5) lo = 5;
        if (hi > 34 - w) hi = 34 - w;
        if (hi < lo) hi = lo;
        int left = lo + rng_int(&s->rng, hi - lo + 1);
        pl->x0 = left * TILE;
        pl->x1 = (left + w + 1) * TILE;         /* the right column is included */
    }
}

void sim_init(Sim *s, uint32_t seed) {
    memset(s, 0, sizeof *s);
    s->rng = seed ? seed : 0x9e3779b9u;
    generate_floors(s);
    Player *p = &s->p;
    p->x = (WALL_LEFT + WALL_RIGHT) * 0.5;
    p->grounded = true;
    p->facing = 1;
    s->view_top = VIEW_START_TOP;
    s->pace = -1;
}

double sim_screen_y(const Sim *s) {
    return s->p.y - s->view_top;
}

/* ---- the view: it catches up when you're high, and creeps up on its own ---- */

int sim_catchup_px(double y) {
    static const struct { double below; int px; } steps[] = {
        {0, 13}, {20, 10}, {40, 8}, {60, 6}, {80, 5}, {100, 4}, {120, 3}, {140, 2}, {160, 1},
    };
    for (unsigned i = 0; i < sizeof steps / sizeof steps[0]; i++)
        if (y < steps[i].below) return steps[i].px;
    return 0;
}

static void scroll_step(Sim *s) {
    int amount = sim_catchup_px(sim_screen_y(s));
    s->scrolled += amount;
    if (!s->dead) {
        /* The view only creeps up once you've climbed a little. */
        if (s->scrolled > SCROLL_START_PX) {
            if (s->pace < 0) s->pace = 0;
            amount += s->pace == 0 ? (int)(s->tick & 1) : s->pace;
        }
        if (s->pace < MAX_PACE && s->tick > (uint64_t)PACE_TICKS * (s->pace_steps + 1)) {
            s->pace++;
            s->pace_steps++;
            s->faster_timer = FASTER_TICKS;
            s->events |= EV_FASTER;
        }
    }
    s->view_top -= amount;
    if (s->faster_timer > 0) s->faster_timer--;
}

static void check_fall(Sim *s) {
    Player *p = &s->p;
    if (!s->dead && sim_screen_y(s) > DEATH_Y) {
        s->dead = true;
        s->events |= EV_OUT;
        p->grounded = false;
        p->combo_timer = 0;             /* a combo still running is lost */
        p->combo_floors = 0;
        p->combo_jumps = 0;
    }
    if (s->dead && !s->over && sim_screen_y(s) > GAME_OVER_Y) {
        s->over = true;
        s->events |= EV_OVER;
    }
}

const Platform *sim_floor(const Sim *s, int n) {
    if (n < 0 || n >= NUM_FLOORS) return NULL;
    return &s->floors[n];
}

/* The middle 60% of the body has to be over the platform. */
static bool stands_on(const Platform *pl, double x) {
    if (!pl) return false;
    return x + FOOT_HALF >= pl->x0 && x - FOOT_HALF < pl->x1;     /* either foot probe on it */
}

static void start_spin(Player *p, int dir) {
    p->spinning = true;
    p->spin_dir = dir;
}

/* ---- combos ---- */

int sim_praise_tier(int floors) {
    static const int upto[] = {6, 14, 24, 34, 49, 69, 99, 139, 199};
    for (int i = 0; i < 9; i++)
        if (floors <= upto[i]) return i;
    return 9;
}

const char *sim_praise_word(int tier) {
    static const char *words[] = {
        "NICE!", "SLICK!", "SHARP!", "SOARING!", "BLAZING!",
        "STELLAR!", "WILD!", "COSMIC!", "MYTHIC!", "TRANSCENDENT!",
    };
    if (tier < 0) tier = 0;
    if (tier > 9) tier = 9;
    return words[tier];
}

static void end_combo(Sim *s) {
    Player *p = &s->p;
    /* A combo needs at least two multi-floor jumps to count. */
    if (p->combo_jumps > 1) {
        s->events |= EV_COMBO_END;
        p->combo_points += p->combo_floors * p->combo_floors;
        p->last_combo = p->combo_floors;
        if (p->combo_floors > p->best_combo) p->best_combo = p->combo_floors;
        p->praise_tier = sim_praise_tier(p->combo_floors);
        p->praise_timer = PRAISE_TICKS;
    }
    p->combo_floors = 0;
    p->combo_jumps = 0;
}

void sim_update_combo(Sim *s) {
    Player *p = &s->p;
    if (p->praise_timer > 0) p->praise_timer--;
    if (p->combo_timer > 0 && --p->combo_timer == 0) end_combo(s);
    if (!p->grounded) return;

    int n = p->ground_floor;
    int d = n - p->floor;
    if (d >= 2) {                       /* multi-floor jump: start or extend */
        if (p->combo_timer > 0) {
            p->combo_floors += d;
            p->combo_jumps++;
            s->events |= EV_COMBO_UP;
        } else {
            p->combo_floors = d;
            p->combo_jumps = 1;
        }
        p->combo_timer = COMBO_TICKS;
    } else if (d != 0 && p->combo_timer > 0) {
        p->combo_timer = 1;             /* one floor up, or down: combo ends next tick */
    }
    p->floor = n;
    if (n > p->best_floor) p->best_floor = n;
}

int sim_score(const Sim *s) {
    return FLOOR_POINTS * s->p.floor + s->p.combo_points;
}

/* ---- one tick ---- */

void sim_step(Sim *s, uint8_t in) {
    Player *p = &s->p;
    s->events = 0;
    if (s->over) return;
    if (s->dead) in = 0;
    s->tick++;

    /* Running */
    if (in & IN_LEFT) {
        if (p->vx > 0) p->vx *= TURN_DAMP;
        p->vx -= RUN_ACCEL;
    } else if (in & IN_RIGHT) {
        if (p->vx < 0) p->vx *= TURN_DAMP;
        p->vx += RUN_ACCEL;
    } else {
        p->vx *= FRICTION;
    }

    /* Jumping: from the ground (or just off an edge); jump power is twice your running speed.
       A fresh press in the air is remembered for a few ticks and fires on landing. */
    bool can_jump = p->grounded || p->coyote > 0;
    bool fresh = (in & IN_JUMP) && !p->jump_latched;
    if (p->jump_buffer > 0) p->jump_buffer--;
    if (p->coyote > 0 && !p->grounded) p->coyote--;
    if (!(in & IN_JUMP)) p->jump_latched = false;
    if (fresh && !can_jump) {
        p->jump_buffer = JUMP_BUFFER_TICKS;
        p->jump_latched = true;
    }
    if (can_jump && (fresh || p->jump_buffer > 0 || ((in & IN_JUMP) && s->hold_to_jump))) {
        p->jump_buffer = 0;
        p->coyote = 0;
        double power = 2.0 * fabs(p->vx);
        if (power < SPEED_CAP) power = SPEED_CAP;
        p->vy = -power;
        p->grounded = false;
        p->jump_latched = true;
        p->last_jump_vy = p->vy;
        p->jumps++;
        s->events |= EV_JUMP;
        p->spinning = false;
        p->spin_angle = 0;
        if (p->vy < JUMP_SPIN_VY) start_spin(p, p->vx >= 0 ? 1 : -1);
    }

    /* Move */
    if (p->vx > SPEED_CAP) p->vx = SPEED_CAP;
    if (p->vx < -SPEED_CAP) p->vx = -SPEED_CAP;
    if (p->vy > SPEED_CAP) p->vy = SPEED_CAP;
    if (p->vy < RISE_CAP) p->vy = RISE_CAP;

    double old_y = p->y;
    p->x += p->vx;
    p->y += p->vy;

    if (p->x < WALL_LEFT) {
        p->x = WALL_LEFT;
        p->vx *= WALL_BOUNCE;
        s->events |= EV_WALL;
        s->wall_speed = fabs(p->vx);
        if (!p->grounded && fabs(p->vx) > WALL_SPIN_VX) start_spin(p, 1);
    } else if (p->x > WALL_RIGHT) {
        p->x = WALL_RIGHT;
        p->vx *= WALL_BOUNCE;
        s->events |= EV_WALL;
        s->wall_speed = fabs(p->vx);
        if (!p->grounded && fabs(p->vx) > WALL_SPIN_VX) start_spin(p, -1);
    }

    if (!p->grounded) p->vy += GRAVITY;

    /* Ground contact */
    if (p->grounded) {
        if (!stands_on(sim_floor(s, p->ground_floor), p->x)) {
            p->grounded = false;        /* walked off the edge */
            p->vy = 0;
            p->coyote = COYOTE_TICKS;
        }
    } else if (!s->dead && p->y > old_y) {
        /* Falling: land on the first platform whose top we crossed. */
        int hi = (int)floor(-old_y / FLOOR_SPACING + 1e-9);
        int lo = (int)ceil(-p->y / FLOOR_SPACING - 1e-9);
        for (int n = hi; n >= lo; n--) {
            if (stands_on(sim_floor(s, n), p->x)) {
                s->land_speed = p->vy;
                s->events |= EV_LAND;
                p->y = -n * FLOOR_SPACING;
                p->vy = 0;
                p->grounded = true;
                p->ground_floor = n;
                p->spinning = false;
                p->spin_angle = 0;
                break;
            }
        }
    }

    if (p->spinning) p->spin_angle += p->spin_dir * SPIN_RATE;
    if (p->vx > 0.5) p->facing = 1;
    else if (p->vx < -0.5) p->facing = -1;

    scroll_step(s);
    check_fall(s);
    sim_update_combo(s);
}
