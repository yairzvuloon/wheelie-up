/* Wheelie Up — deterministic game simulation (no SDL in here).
 *
 * Everything runs at a fixed SIM_HZ; all speeds are "per tick". The same
 * input bytes always produce the same run, so replays are just inputs.
 * The movement numbers match the reference measurements in ../../PLAN.md.
 */
#ifndef WHEELIEUP_SIM_H
#define WHEELIEUP_SIM_H

#include <stdbool.h>
#include <stdint.h>

#define SIM_HZ 50

/* Movement feel */
#define GRAVITY        0.8
#define SPEED_CAP      12.0    /* max |vx|, max fall speed, minimum jump power */
#define RISE_CAP      -100.0
#define RUN_ACCEL      0.3
#define TURN_DAMP      0.7     /* pressing against your motion sheds 30% first */
#define FRICTION       0.9     /* no direction held */
#define WALL_BOUNCE   -0.9
#define WALL_SPIN_VX   4.0     /* airborne wall bounce faster than this spins */
#define JUMP_SPIN_VY  -22.0    /* jumps stronger than this spin */
#define SPIN_RATE      14.0    /* degrees per tick */

/* Combos and score */
#define COMBO_TICKS    100
#define PRAISE_TICKS   80
#define FLOOR_POINTS   10

/* World. y grows downward; floor n's top surface is at y = -n * FLOOR_SPACING. */
#define FLOOR_SPACING   80.0
/* The player's x is the body's centre, and footing is tested 11 px either side. */
#define PLAYER_W        28.0
#define PLAYER_H        44.0
#define FOOT_HALF       11.0
#define WALL_LEFT       85.0                    /* min player x (centre) */
#define WALL_RIGHT      555.0                   /* max player x (centre) */
#define FIELD_LEFT      72.0                    /* inner faces of the drawn walls */
#define FIELD_RIGHT     568.0
#define TILE            16.0                    /* platforms are laid out on 16 px tiles, columns 5..34 */
#define NUM_FLOORS      4000
#define REST_FLOOR_EVERY 50                     /* full-width floor every 50 floors up to 1000, then every 500 */

#define LOOK_EVERY      100                     /* the platforms' look changes every 100 floors */

/* Forgiving jumps and an easy start: */
#define JUMP_BUFFER_TICKS 6     /* a jump pressed up to 0.12 s before landing fires on landing */
#define COYOTE_TICKS      4     /* and you can still jump up to 0.08 s after running off an edge */
#define GAP_START       24.0    /* sideways gap allowed between a floor and the next, at the bottom */
#define GAP_GROWTH      0.15    /* ... growing this much per floor */
#define GAP_MAX         110.0   /* ... up to this, reached at floor 574 */

/* The view. Screen y = world y - view_top. */
#define VIEW_HEIGHT     480.0
#define VIEW_START_TOP  (-(VIEW_HEIGHT - 40.0)) /* ground starts near the bottom */
#define SCROLL_START_PX 100                     /* pace kicks in after this much scroll */
#define PACE_TICKS      1500                    /* pace rises every 30 s ... */
#define MAX_PACE        5                       /* ... up to 5 px per tick */
#define DEATH_Y         540.0                   /* feet this far down the screen: out */
#define GAME_OVER_Y     900.0                   /* ... and the fall ends here */
#define FASTER_TICKS    100

enum { IN_LEFT = 1, IN_RIGHT = 2, IN_JUMP = 4 };

/* What happened during the last sim_step (for sound and effects only). */
enum {
    EV_JUMP       = 1 << 0,     /* see p.last_jump_vy */
    EV_LAND       = 1 << 1,     /* see Sim.land_speed */
    EV_WALL       = 1 << 2,     /* see Sim.wall_speed */
    EV_COMBO_UP   = 1 << 3,     /* a multi-floor jump extended the combo */
    EV_COMBO_END  = 1 << 4,     /* a combo scored; see p.praise_tier */
    EV_FASTER     = 1 << 5,
    EV_OUT        = 1 << 6,     /* fell off the bottom */
    EV_OVER       = 1 << 7,
};

typedef struct { double x0, x1; } Platform;

typedef struct {
    double x, y, vx, vy;        /* x: left edge, y: feet */
    bool grounded;
    int ground_floor;
    int facing;                 /* -1 or +1 */
    bool jump_latched;          /* jump must be released before the next one */
    int jump_buffer;            /* ticks left on an early press */
    int coyote;                 /* ticks left to jump after leaving an edge */
    bool spinning;
    int spin_dir;
    double spin_angle;          /* degrees */
    double last_jump_vy;
    int jumps;

    int floor;                  /* floor last stood on */
    int best_floor;
    int combo_floors, combo_jumps, combo_timer;
    int combo_points;           /* sum of finished combos' floors squared */
    int last_combo, best_combo;
    int praise_tier, praise_timer;
} Player;

typedef struct {
    Player p;
    Platform floors[NUM_FLOORS];
    bool hold_to_jump;          /* option: keep jumping while the key is held */
    uint32_t rng;
    uint64_t tick;

    double view_top;            /* world y of the view's top edge; only moves up */
    double scrolled;            /* total px the view has risen */
    int pace;                   /* -1 = not moving yet, then 0..MAX_PACE */
    int pace_steps;             /* how many timed pace-ups have happened */
    int faster_timer;           /* "FASTER!" banner */
    bool dead;                  /* fell off the bottom; input ignored */
    bool over;                  /* fall finished: show game over */

    uint32_t events;            /* EV_* from the last step */
    double land_speed;          /* fall speed at the last landing */
    double wall_speed;          /* |vx| after the last wall bounce */
} Sim;

void sim_init(Sim *s, uint32_t seed);
double sim_max_gap(int floor);        /* widest sideways gap allowed below floor n */
void sim_step(Sim *s, uint8_t input);
void sim_update_combo(Sim *s);  /* called by sim_step; exposed for tests */
int sim_catchup_px(double feet_screen_y);
double sim_screen_y(const Sim *s); /* player's feet on screen */
const Platform *sim_floor(const Sim *s, int n);
int sim_score(const Sim *s);
int sim_praise_tier(int combo_floors);
const char *sim_praise_word(int tier);

#endif
