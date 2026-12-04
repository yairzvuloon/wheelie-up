#include "art.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================ helpers */

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static SDL_Surface *new_surface(int w, int h) {
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (s) SDL_FillSurfaceRect(s, NULL, 0);
    return s;
}

static void put(SDL_Surface *s, int x, int y, int r, int g, int b, int a) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    Uint8 *p = (Uint8 *)s->pixels + y * s->pitch + x * 4;
    p[0] = (Uint8)clampi(r, 0, 255);
    p[1] = (Uint8)clampi(g, 0, 255);
    p[2] = (Uint8)clampi(b, 0, 255);
    p[3] = (Uint8)clampi(a, 0, 255);
}

static SDL_Texture *to_texture(SDL_Renderer *r, SDL_Surface *s, SDL_ScaleMode mode, SDL_BlendMode blend) {
    if (!s) return NULL;
    SDL_Texture *t = SDL_CreateTextureFromSurface(r, s);
    SDL_DestroySurface(s);
    if (t) {
        SDL_SetTextureScaleMode(t, mode);
        SDL_SetTextureBlendMode(t, blend);
    }
    return t;
}

static uint32_t hash3(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)z * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static double noise01(int x, int y, int z) { return (hash3(x, y, z) & 0xffff) / 65535.0; }

static double smooth(double e0, double e1, double v) {
    double t = (v - e0) / (e1 - e0);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

/* ================================================================ character */

typedef struct { char key; int r, g, b; } PalEntry;

static const PalEntry PAL[] = {
    {'K', 26, 30, 52},   {'H', 226, 255, 244}, {'B', 132, 236, 196}, {'b', 82, 182, 150},
    {'W', 250, 250, 255}, {'E', 22, 26, 44},   {'C', 255, 150, 170}, {'S', 250, 108, 86},
    {'s', 190, 62, 62},  {'F', 66, 72, 110},   {'Y', 255, 222, 140}, {'O', 255, 168, 70},
};

static const PalEntry *pal_find(char c) {
    for (unsigned i = 0; i < sizeof PAL / sizeof PAL[0]; i++)
        if (PAL[i].key == c) return &PAL[i];
    return NULL;
}

static const char *TOP[5] = {
    "................",
    ".....KKKKKK.....",
    "....KHHBBBBK....",
    "...KHBBBBBBBK...",
    "..KBBBBBBBBBBK..",
};
static const char *EYES_OPEN[3]  = {"..KBBWWBBBWWBK..", "..KBBWEBBBWEBK..", "..KBBWEBBBWEBK.."};
static const char *EYES_SHUT[3]  = {"..KBBBBBBBBBBK..", "..KBBKKBBBKKBK..", "..KBBBBBBBBBBK.."};
static const char *EYES_UP[3]    = {"..KBBWEBBBWEBK..", "..KBBWEBBBWEBK..", "..KBBWWBBBWWBK.."};
static const char *EYES_WIDE[3]  = {"..KBWWWBBWWWBK..", "..KBWWEBBWWEBK..", "..KBWWWBBWWWBK.."};
static const char *MID[3] = {
    "..KBCBBBBBBBCK..",
    "..KBBBBBKKBBBK..",
    "..KbBBBBBBBBbK..",
};
static const char *SCARF_DOWN[3] = {"..KSSSSSSSSSSK..", ".sKsSSSSSSSSsK..", "ssKbBBBBBBBBbK.."};
static const char *SCARF_UP[3]   = {"ssKSSSSSSSSSSK..", ".sKsSSSSSSSSsK..", "..KbBBBBBBBBbK.."};
static const char *LOWER[5] = {
    "..KbBBBBBBBBbK..",
    "..KbbBBBBBBbbK..",
    "...KbBBBBBBbK...",
    "...KbbbbbbbbK...",
    "....KKKKKKKK....",
};
static const char *LEGS_STAND[5] = {
    "....KFFK.KFFK...", "....KFFK.KFFK...", "...KFFFK.KFFFK..", "...KKKKK.KKKKK..", "................",
};
static const char *LEGS_STRIDE[5] = {
    "...KFFK...KFFK..", "..KFFK.....KFFK.", ".KFFFK......KFFK", ".KKKKK......KKKK", "................",
};
static const char *LEGS_PASS[5] = {
    ".....KFFFK......", ".....KFFK.......", "....KFFFK.......", "....KKKKK.......", "................",
};
static const char *LEGS_TUCK[5] = {
    "....KFFKKFFK....", "....KFFKKFFK....", "....KKKKKKKK....", "................", "................",
};
static const char *LEGS_DANGLE[5] = {
    "...KFFK..KFFK...", "..KFFK....KFFK..", "..KKKK....KKKK..", "................", "................",
};

static const char *LANTERN[10] = {
    "..KKKK..", "...KK...", ".KKKKKK.", "KYYYYYYK", "KYOOOOYK",
    "KYOOOOYK", "KYOOOOYK", "KYYYYYYK", ".KKKKKK.", "..K..K..",
};

typedef struct {
    const char **eyes, **scarf, **legs;
    bool mirror_legs;
    int body_dy;                /* 1 = body sits one pixel lower */
} FrameSpec;

static const FrameSpec FRAMES[FR_COUNT] = {
    [FR_IDLE]  = {EYES_OPEN, SCARF_DOWN, LEGS_STAND, false, 0},
    [FR_BLINK] = {EYES_SHUT, SCARF_DOWN, LEGS_STAND, false, 0},
    [FR_RUN0]  = {EYES_OPEN, SCARF_UP, LEGS_STRIDE, false, 0},
    [FR_RUN1]  = {EYES_OPEN, SCARF_DOWN, LEGS_PASS, false, 1},
    [FR_RUN2]  = {EYES_OPEN, SCARF_UP, LEGS_STRIDE, true, 0},
    [FR_RUN3]  = {EYES_OPEN, SCARF_DOWN, LEGS_PASS, true, 1},
    [FR_JUMP]  = {EYES_UP, SCARF_UP, LEGS_TUCK, false, 0},
    [FR_FALL]  = {EYES_WIDE, SCARF_UP, LEGS_DANGLE, false, 0},
};

static void plot_row(SDL_Surface *s, int ox, int y, const char *row, bool mirror) {
    for (int x = 0; x < SPR_W; x++) {
        char c = row[mirror ? SPR_W - 1 - x : x];
        const PalEntry *e = pal_find(c);
        if (e) put(s, ox + x, y, e->r, e->g, e->b, 255);
    }
}

static int bad_rows(const char **rows, int n, int width) {
    int bad = 0;
    for (int i = 0; i < n; i++) {
        if ((int)strlen(rows[i]) != width) { bad++; continue; }
        for (int x = 0; x < width; x++)
            if (rows[i][x] != '.' && !pal_find(rows[i][x])) { bad++; break; }
    }
    return bad;
}

/* ---------------------------------------------------------------- Roller: climber in a wheelchair
 *
 * Drawn at double resolution (32x48 art pixels, shown 1:1) so the face reads: a three-quarter
 * head with a textured quiff and faded sides, thick brows, rectangular glasses, brown eyes,
 * a trimmed full beard and a smile; black tee, navy pinstripe shorts, tan shoes, a smartwatch,
 * and a black wheelchair with silver push rims. Faces right.
 */

#define RW 32
#define RH 48
#define R_LAST 44               /* lowest filled row; the outline takes 45, rows 46-47 stay empty */

static const PalEntry RPAL[] = {
    {'K', 34, 24, 26},   {'h', 64, 40, 28},   {'d', 96, 62, 42},   {'a', 140, 98, 66},
    {'f', 150, 118, 100}, {'k', 238, 182, 144}, {'i', 252, 210, 176}, {'n', 200, 140, 108},
    {'r', 70, 48, 36},   {'q', 46, 32, 24},   {'g', 84, 90, 100},  {'W', 250, 250, 250},
    {'e', 110, 66, 36},  {'E', 24, 16, 14},   {'m', 186, 104, 94}, {'M', 110, 36, 38},
    {'T', 30, 30, 36},   {'t', 56, 56, 68},   {'N', 38, 44, 82},   {'P', 104, 112, 160},
    {'L', 190, 140, 84}, {'l', 136, 96, 56},  {'D', 50, 52, 62},   {'G', 26, 26, 30},
    {'R', 206, 212, 222}, {'S', 150, 156, 168}, {'x', 62, 64, 76},  {'w', 20, 20, 24},
};

static const PalEntry *rpal_find(char c) {
    for (unsigned i = 0; i < sizeof RPAL / sizeof RPAL[0]; i++)
        if (RPAL[i].key == c) return &RPAL[i];
    return NULL;
}

#define HEAD_W 18
#define HEAD_ROWS 20
#define HEAD_X 7

static const char *R_HEAD[HEAD_ROWS] = {
    "......KKK.KK......",
    "....KKaaKKadK.K...",
    "...KadddKaddhKhK..",
    "..KhaddhhaddhhdhK.",
    "..KhhdhhhhdhhhhhK.",
    "..KfhhhhhhhhhhhhK.",
    "..KffhhhhhhhhhhhK.",
    "..Kffiiiiiiiiiik..",
    "..Kfkhhhhkkkhhhhk.",
    ".nfkgggggkkgggggk.",
    ".nnggWeEggggWeEgk.",
    ".nnkgknkgkkgknkgk.",
    "..nkgggggkngggggk.",
    "..rkkiikknnkiikkr.",
    "..rrkkkrrrrrrkkrr.",
    "..rrrrrmMMMMmrrrr.",
    "...rrrrrmmmrrrrr..",
    "....rrrrrrrrrrr...",
    ".....qrrrrrrrq....",
    ".......qqqq.......",
};
static const char *R_BLINK[2] = {".nnggkkkggggkkkgk.", ".nnkgnnngkkgnnngk."};
static const char *R_HAPPY[2] = {".nnggnnnggggnnngk.", ".nnkgkkkgkkgkkkgk."};
static const char *R_LAUGH[2] = {"..rrrrMWWWWMrrrr..", "...rrrrMMMMMrrrr.."};
static const char *R_GASP[2]  = {"..rrrrrrMMrrrrrr..", "...rrrrrMMrrrrr..."};

static int roller_bad_rows(void) {
    int bad = 0;
    const char *extra[] = {R_BLINK[0], R_BLINK[1], R_HAPPY[0], R_HAPPY[1],
                           R_LAUGH[0], R_LAUGH[1], R_GASP[0], R_GASP[1]};
    for (int i = 0; i < HEAD_ROWS + 8; i++) {
        const char *row = i < HEAD_ROWS ? R_HEAD[i] : extra[i - HEAD_ROWS];
        if ((int)strlen(row) != HEAD_W) { bad++; continue; }
        for (int x = 0; x < HEAD_W; x++)
            if (row[x] != '.' && !rpal_find(row[x])) { bad++; break; }
    }
    return bad;
}

typedef struct { char px[RH][RW]; bool see_through[RH][RW]; } Canvas;

static void cv_set(Canvas *c, int x, int y, char k) {
    if (x >= 0 && y >= 0 && x < RW && y <= R_LAST) c->px[y][x] = k;
}

static void cv_head_row(Canvas *c, int y, const char *row) {
    for (int x = 0; x < HEAD_W; x++)
        if (row[x] != '.') cv_set(c, HEAD_X + x, y, row[x]);
}

/* A line `thick` pixels wide (1 = thin). */
static void cv_line(Canvas *c, double x0, double y0, double x1, double y1, double thick, char k) {
    int n = (int)ceil(fmax(fabs(x1 - x0), fabs(y1 - y0)) * 3) + 1;
    double rad = (thick - 1) / 2.0;
    for (int i = 0; i <= n; i++) {
        double t = (double)i / n, px = x0 + (x1 - x0) * t, py = y0 + (y1 - y0) * t;
        for (int y = (int)floor(py - rad - 0.5); y <= (int)ceil(py + rad + 0.5); y++)
            for (int x = (int)floor(px - rad - 0.5); x <= (int)ceil(px + rad + 0.5); x++)
                if (fabs(x - px) <= rad + 0.5 && fabs(y - py) <= rad + 0.5) cv_set(c, x, y, k);
    }
}

static void cv_ellipse(Canvas *c, double cx, double cy, double rx, double ry, char k) {
    for (int y = (int)floor(cy - ry); y <= (int)ceil(cy + ry); y++)
        for (int x = (int)floor(cx - rx); x <= (int)ceil(cx + rx); x++) {
            double dx = (x - cx) / rx, dy = (y - cy) / ry;
            if (dx * dx + dy * dy <= 1.0) cv_set(c, x, y, k);
        }
}

#define WHEEL_CX 12.5
#define WHEEL_CY 35.0
#define WHEEL_R 9.6

static void cv_wheel(Canvas *c, double spin_deg) {
    for (int y = 0; y <= R_LAST; y++)
        for (int x = 0; x < RW; x++) {
            double dx = x - WHEEL_CX, dy = y - WHEEL_CY, d = sqrt(dx * dx + dy * dy);
            if (d > WHEEL_R) continue;
            if (d > WHEEL_R - 1.7) c->px[y][x] = 'G';                    /* tyre */
            else if (d > WHEEL_R - 2.3) c->px[y][x] = 'w';               /* gap */
            else if (d > WHEEL_R - 3.3) c->px[y][x] = 'R';               /* push rim */
            else { c->px[y][x] = 'x'; c->see_through[y][x] = true; }     /* inside the wheel */
            if (d > WHEEL_R - 3.3 && d <= WHEEL_R - 2.3 && dy < -dx * 0.6 - 2) c->px[y][x] = 'W';  /* shine */
        }
    double a0 = spin_deg * 3.14159265358979 / 180.0, len = WHEEL_R - 3.3;
    for (int k = 0; k < 8; k++) {
        double a = a0 + k * 3.14159265358979 / 4.0;
        cv_line(c, WHEEL_CX, WHEEL_CY, WHEEL_CX + cos(a) * len, WHEEL_CY + sin(a) * len, 1, 'S');
    }
    cv_ellipse(c, WHEEL_CX, WHEEL_CY, 1.6, 1.6, 'D');
    cv_set(c, (int)floor(WHEEL_CX + 0.5), (int)floor(WHEEL_CY + 0.5), 'R');
}

typedef struct {
    double spin;                /* spoke angle, degrees */
    double hand;                /* where the hand holds the rim: degrees, 0 = front, -90 = top */
    int face;                   /* 0 smile, 1 blink, 2 laugh, 3 gasp */
    int lift;                   /* casters raised, px */
} RollerSpec;

static const RollerSpec RFRAMES[FR_COUNT] = {
    [FR_IDLE]  = {0, -35, 0, 0},
    [FR_BLINK] = {0, -35, 1, 0},
    [FR_RUN0]  = {0, -85, 0, 0},
    [FR_RUN1]  = {11.25, -60, 0, 0},
    [FR_RUN2]  = {22.5, -35, 0, 0},
    [FR_RUN3]  = {33.75, -10, 0, 0},
    [FR_JUMP]  = {0, -70, 2, 2},
    [FR_FALL]  = {0, -30, 3, 2},
};

static void roller_frame(SDL_Surface *s, int ox, const RollerSpec *f) {
    Canvas c;
    memset(c.px, '.', sizeof c.px);
    memset(c.see_through, 0, sizeof c.see_through);
    int lift = f->lift;

    /* chair back and push handle, behind everything */
    cv_line(&c, 5, 18, 5, 32, 2, 'D');
    cv_line(&c, 2, 18, 5, 18, 2, 'D');

    /* torso: a roomy black tee, lighter on the back */
    for (int y = 18; y <= 32; y++) {
        double u = (y - 18) / 14.0;
        int x0 = 7 - (u > 0.2 && u < 0.8), x1 = 19 + (int)floor(3.2 * sin(u * 3.14159265358979) + 0.5);
        for (int x = x0; x <= x1; x++) cv_set(&c, x, y, x <= x0 + 1 ? 't' : 'T');
    }
    cv_line(&c, 9, 18, 17, 18, 1, 'T');                          /* collar line under the beard */

    /* head and face */
    for (int i = 0; i < HEAD_ROWS; i++) cv_head_row(&c, i, R_HEAD[i]);
    if (f->face == 1) { cv_head_row(&c, 10, R_BLINK[0]); cv_head_row(&c, 11, R_BLINK[1]); }
    if (f->face == 2) {
        cv_head_row(&c, 10, R_HAPPY[0]); cv_head_row(&c, 11, R_HAPPY[1]);
        cv_head_row(&c, 15, R_LAUGH[0]); cv_head_row(&c, 16, R_LAUGH[1]);
    }
    if (f->face == 3) { cv_head_row(&c, 15, R_GASP[0]); cv_head_row(&c, 16, R_GASP[1]); }

    /* seat, shorts with pinstripes, shins, shoes on the footplate */
    cv_line(&c, 6, 33, 22, 33, 2, 'D');
    for (int y = 28; y <= 33; y++)
        for (int x = 12; x <= 27 - (y < 29) - (y > 32); x++) cv_set(&c, x, y, (y == 29 || y == 32) && x % 2 ? 'P' : 'N');
    cv_line(&c, 26, 34 - lift, 26, 39 - lift, 3, 'k');
    cv_line(&c, 27, 34 - lift, 27, 39 - lift, 1, 'n');
    cv_line(&c, 24, 40 - lift, 30, 40 - lift, 2, 'L');           /* shoe */
    cv_line(&c, 30, 41 - lift, 31, 41 - lift, 1, 'L');
    cv_line(&c, 24, 42 - lift, 31, 42 - lift, 1, 'l');           /* sole */
    cv_line(&c, 22, 34, 24, 41 - lift, 2, 'D');                  /* frame down to the footplate */
    cv_line(&c, 22, 43 - lift, 31, 43 - lift, 1, 'D');           /* footplate */
    cv_ellipse(&c, 21, 42.5 - lift, 1.6, 1.6, 'G');              /* caster */

    /* the near wheel, over the hip */
    cv_wheel(&c, f->spin);

    /* arm: sleeve, forearm, watch, hand gripping the rim */
    double a = f->hand * 3.14159265358979 / 180.0, rr = WHEEL_R - 2.8;
    double hx = WHEEL_CX + cos(a) * rr, hy = WHEEL_CY + sin(a) * rr;
    double sx = 12.5, sy = 21.5;
    double ex = sx + (hx - sx) * 0.42, ey = sy + (hy - sy) * 0.42 + 1.5;   /* elbow, slightly back */
    cv_line(&c, sx, sy, ex, ey, 4, 'T');
    cv_line(&c, ex, ey, hx, hy, 3, 'k');
    double wx = ex + (hx - ex) * 0.62, wy = ey + (hy - ey) * 0.62;
    cv_ellipse(&c, wx, wy, 1.6, 1.6, 'w');                       /* watch */
    cv_ellipse(&c, hx, hy, 1.8, 1.8, 'k');                       /* hand */
    cv_set(&c, (int)floor(hx + 1.5), (int)floor(hy + 0.5), 'n');

    for (int y = 0; y <= R_LAST + 1; y++)
        for (int x = 0; x < RW; x++) {
            char k = y <= R_LAST ? c.px[y][x] : '.';
            const PalEntry *e = k != '.' ? rpal_find(k) : NULL;
            if (e) { put(s, ox + x, y, e->r, e->g, e->b, 255); continue; }
            static const int nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (int j = 0; j < 4; j++) {
                int nx = x + nb[j][0], ny = y + nb[j][1];
                if (nx < 0 || ny < 0 || nx >= RW || ny > R_LAST || c.see_through[ny][nx]) continue;
                if (c.px[ny][nx] != '.') { put(s, ox + x, y, 34, 24, 26, 255); break; }
            }
        }
}

static SDL_Texture *make_roller(SDL_Renderer *r) {
    SDL_Surface *s = new_surface(RW * FR_COUNT, RH);
    if (!s) return NULL;
    for (int f = 0; f < FR_COUNT; f++) roller_frame(s, f * RW, &RFRAMES[f]);
    return to_texture(r, s, SDL_SCALEMODE_NEAREST, SDL_BLENDMODE_BLEND);
}

const char *art_char_name(int who) {
    static const char *names[CHAR_COUNT] = {"MINTY", "ROLLER"};
    return who >= 0 && who < CHAR_COUNT ? names[who] : names[0];
}

int art_validate(void) {
    const char **sets16[] = {TOP, EYES_OPEN, EYES_SHUT, EYES_UP, EYES_WIDE, MID, SCARF_DOWN,
                             SCARF_UP, LOWER, LEGS_STAND, LEGS_STRIDE, LEGS_PASS, LEGS_TUCK, LEGS_DANGLE};
    const int counts[] = {5, 3, 3, 3, 3, 3, 3, 3, 5, 5, 5, 5, 5, 5};
    int bad = 0;
    for (unsigned i = 0; i < sizeof counts / sizeof counts[0]; i++) bad += bad_rows(sets16[i], counts[i], SPR_W);
    bad += bad_rows(LANTERN, 10, 8);
    bad += roller_bad_rows();
    return bad;
}

static SDL_Texture *make_player(SDL_Renderer *r) {
    SDL_Surface *s = new_surface(SPR_W * FR_COUNT, SPR_H);
    if (!s) return NULL;
    for (int f = 0; f < FR_COUNT; f++) {
        const FrameSpec *fs = &FRAMES[f];
        int ox = f * SPR_W, dy = fs->body_dy;
        for (int i = 0; i < 5; i++) plot_row(s, ox, 19 + i, fs->legs[i], fs->mirror_legs);
        for (int i = 0; i < 5; i++) plot_row(s, ox, 0 + i + dy, TOP[i], false);
        for (int i = 0; i < 3; i++) plot_row(s, ox, 5 + i + dy, fs->eyes[i], false);
        for (int i = 0; i < 3; i++) plot_row(s, ox, 8 + i + dy, MID[i], false);
        for (int i = 0; i < 3; i++) plot_row(s, ox, 11 + i + dy, fs->scarf[i], false);
        for (int i = 0; i < 5; i++) plot_row(s, ox, 14 + i + dy, LOWER[i], false);
    }
    return to_texture(r, s, SDL_SCALEMODE_NEAREST, SDL_BLENDMODE_BLEND);
}

static SDL_Texture *make_lantern(SDL_Renderer *r) {
    SDL_Surface *s = new_surface(8, 10);
    if (!s) return NULL;
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 8; x++) {
            const PalEntry *e = pal_find(LANTERN[y][x]);
            if (e) put(s, x, y, e->r, e->g, e->b, 255);
        }
    return to_texture(r, s, SDL_SCALEMODE_NEAREST, SDL_BLENDMODE_BLEND);
}

/* ================================================================ platforms */

#define PLAT_H 18               /* thick blocks; the top surface is what you stand on */
#define PLAT_TEX 26             /* plus room below for icicles, drips and vines */

static const char *THEME_NAMES[MATERIALS] = {
    "SNOW & ICE", "WOOD", "BUBBLEGUM", "STONE", "STEEL", "JUNGLE",
    "BONE", "CLOUD", "CANDY", "CRYSTAL", "GOLD",
};

const char *art_theme_name(int m) { return THEME_NAMES[((m % MATERIALS) + MATERIALS) % MATERIALS]; }

int art_theme(int floor) { return (floor / THEME_EVERY) % MATERIALS; }

static int shade(int c, double k) { return clampi((int)(c * k), 0, 255); }

/* One pixel of a platform. px: pattern x (0..15 repeats seamlessly in the middle); lx: distance
   from the platform's end (99 in the middle); y: 0 = top surface. Returns false for empty. */
static bool theme_px(int m, int px, int lx, int y, int *R, int *G, int *B) {
    int r = 0, g = 0, b = 0;
    double k = 1.0;
    int hang = 0;                           /* length of what hangs below at this column */
    uint32_t col = hash3(px, m, 77);
    switch (m) {
    case 0: {   /* snow cap over blue ice; icicles */
        int depth = 3 + (int)(noise01(px, 0, 11) * 3);
        if (y < depth || (y == depth && noise01(px, 1, 12) > 0.5)) {
            r = 246; g = 250; b = 255;
            if (y == depth - 1) { r = 210; g = 226; b = 246; }
        } else {
            r = 132; g = 200; b = 238;
            k = ((px / 3 + y / 2) & 1) ? 1.0 : 0.9;
            if ((px * 3 + y * 5) % 17 == 0) k = 1.3;          /* glints */
            if ((px + 2 * y) % 13 == 0) k = 0.72;             /* cracks */
        }
        hang = (col % 5 == 0) ? 3 + (int)(col >> 8) % 6 : 0;
        if (y >= PLAT_H) {
            int len = hang, d = y - PLAT_H;
            if (d >= len) return false;
            r = 196; g = 232; b = 255;
            k = 1.0 - 0.25 * d / (len ? len : 1);
            goto done;
        }
        break;
    }
    case 1: {   /* planks */
        r = 176; g = 116; b = 62;
        k = 0.9 + 0.14 * noise01(px / 4, y, 21);
        if (y == 6 || y == 12) k = 0.7;                       /* plank joins */
        if ((y == 3 || y == 9 || y == 15) && noise01(px, y, 22) > 0.4) k *= 0.85;   /* grain */
        if (px == 15) k = 0.62;                               /* board ends */
        if ((px == 13 || px == 2) && (y == 3 || y == 15)) { r = 70; g = 70; b = 80; k = 1; }  /* nails */
        break;
    }
    case 2: {   /* bubblegum with drips */
        r = 250; g = 118; b = 178;
        if (y == 2 || y == 3) k = (px % 16 < 10) ? 1.25 : 1.0;  /* gloss */
        double bx = (px % 16) - 10, by = y - 10;
        if (bx * bx + by * by < 7) { r = 255; g = 168; b = 210; }
        hang = (col % 4 == 0) ? 2 + (int)(col >> 8) % 5 : 0;
        if (y >= PLAT_H) {
            if (y - PLAT_H >= hang) return false;
            r = 236; g = 96; b = 160;
            goto done;
        }
        break;
    }
    case 3: {   /* stone bricks */
        int row = y / 6, bx = (px + (row & 1) * 8) % 16;
        r = 150; g = 148; b = 160;
        if (y % 6 == 5 || bx == 15) k = 0.55;
        else k = 0.85 + 0.25 * noise01((px + (row & 1) * 8) / 16, row, 31) + 0.06 * noise01(px, y, 32);
        break;
    }
    case 4: {   /* steel with rivets */
        r = 168; g = 178; b = 194;
        k = 0.82 + 0.3 * (1.0 - fabs(y - 6.0) / 12.0);
        if (y == 8) k = 0.6;
        if ((px % 8 == 3) && (y == 3 || y == 13)) { k = 1.35; }
        if ((px % 8 == 4) && (y == 4 || y == 14)) { k = 0.55; }
        break;
    }
    case 5: {   /* leafy jungle with hanging vines */
        r = 74; g = 164; b = 66;
        k = 0.75 + 0.45 * noise01(px / 2, y / 2, 51);
        if (y > 11) { r = 112; g = 82; b = 52; k = 0.85 + 0.2 * noise01(px, y, 52); }   /* roots/earth */
        hang = (col % 3 == 0) ? 3 + (int)(col >> 8) % 7 : 0;
        if (y >= PLAT_H) {
            if (y - PLAT_H >= hang) return false;
            r = 60; g = 150; b = 56;
            if (y - PLAT_H == hang - 1) { r = 110; g = 210; b = 90; }    /* leaf tip */
            goto done;
        }
        break;
    }
    case 6: {   /* bone */
        r = 236; g = 226; b = 198;
        k = 0.92 + 0.1 * noise01(px, y / 3, 61);
        if (y == 9 && px % 16 > 3 && px % 16 < 12) k = 0.8;  /* hairline crack */
        if (lx < 6) { double dy = fabs(y - 8.5); if (dy > 8 - lx) return false; }  /* knobbly ends */
        break;
    }
    case 7: {   /* cloud: puffy with a soft lumpy underside */
        r = 248; g = 250; b = 255;
        double bump = 2.5 + 2.5 * sin((px % 16) * 0.39);
        if (y > PLAT_H - 4 + bump) return false;
        k = y > 10 ? 0.88 : 1.0;
        if (y > 12) { r = 214; g = 226; b = 246; }
        if (y >= PLAT_H) return false;
        break;
    }
    case 8: {   /* candy stripes */
        bool red = ((px + y) / 4) & 1;
        if (red) { r = 236; g = 64; b = 84; } else { r = 255; g = 244; b = 240; }
        if (y == 1 || y == 2) k = 1.08;
        break;
    }
    case 9: {   /* crystal with shards below */
        r = 168; g = 108; b = 236;
        k = ((px / 4 + y / 4) & 1) ? 1.0 : 0.82;
        if ((px + y) % 9 == 0) k = 1.45;
        hang = (col % 4 == 1) ? 2 + (int)(col >> 8) % 5 : 0;
        if (y >= PLAT_H) {
            int d = y - PLAT_H;
            if (d >= hang) return false;
            r = 200; g = 150; b = 255;
            goto done;
        }
        break;
    }
    default: {  /* gold with studs */
        r = 236; g = 186; b = 64;
        k = 0.85 + 0.3 * (1.0 - fabs(y - 4.0) / 14.0);
        if ((px % 8 == 4) && y >= 7 && y <= 9) { r = 255; g = 240; b = 170; }
        if ((px * 2 + y) % 23 == 0) k = 1.3;
        break;
    }
    }
    if (y >= PLAT_H) return false;
    if (y <= 1) k *= 1.15;                      /* lit top edge */
    if (y >= PLAT_H - 3) k *= 0.75;             /* shaded underside */
done:
    *R = shade(r, k); *G = shade(g, k); *B = shade(b, k);
    return true;
}

static SDL_Texture *make_platforms(SDL_Renderer *r) {
    SDL_Surface *s = new_surface(32, PLAT_TEX * MATERIALS);
    if (!s) return NULL;
    for (int m = 0; m < MATERIALS; m++)
        for (int y = 0; y < PLAT_H; y++)       /* hangers are drawn per platform, see draw_hangers */
            for (int x = 0; x < 32; x++) {
                int lx = x < 8 ? x : x >= 24 ? 31 - x : 99;           /* distance from an end */
                int px = x < 8 ? x + 8 : x >= 24 ? x - 16 : x;        /* caps continue the pattern */
                if (y < PLAT_H) {                                     /* round the block's corners */
                    if (lx == 0 && (y < 2 || y > PLAT_H - 3)) continue;
                    if (lx == 1 && (y == 0 || y == PLAT_H - 1)) continue;
                } else if (lx < 2) continue;
                int R, G, B;
                if (!theme_px(m, px, lx, y, &R, &G, &B)) continue;
                if (y < PLAT_H && (lx == 0 || y == PLAT_H - 1)) { R = R * 45 / 100; G = G * 45 / 100; B = B * 45 / 100; }
                put(s, x, m * PLAT_TEX + y, R, G, B, 255);
            }
    return to_texture(r, s, SDL_SCALEMODE_NEAREST, SDL_BLENDMODE_BLEND);
}

/* ================================================================ walls, light, sky */

static SDL_Texture *make_wall(SDL_Renderer *r) {
    SDL_Surface *s = new_surface(64, 64);
    if (!s) return NULL;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int row = y / 16, bx = (x + (row & 1) * 16) % 64, brick = bx / 32;
            int in_x = bx % 32, in_y = y % 16;
            if (in_x >= 30 || in_y >= 14) { put(s, x, y, 24, 26, 44, 255); continue; }   /* mortar */
            double k = 0.85 + 0.3 * noise01(brick, row, 11);
            k *= 0.94 + 0.1 * noise01(x, y, 12);
            if (in_y == 0) k *= 1.25;
            if (in_y == 13 || in_x == 29) k *= 0.75;
            if (noise01(x / 2, y / 2, 13) > 0.97) k *= 0.6;                            /* chips */
            put(s, x, y, (int)(56 * k), (int)(60 * k), (int)(94 * k), 255);
        }
    return to_texture(r, s, SDL_SCALEMODE_NEAREST, SDL_BLENDMODE_BLEND);
}

static SDL_Texture *make_glow(SDL_Renderer *r) {
    SDL_Surface *s = new_surface(64, 64);
    if (!s) return NULL;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            double d = hypot(x - 31.5, y - 31.5) / 32.0;
            double a = d >= 1 ? 0 : (1 - d) * (1 - d);
            put(s, x, y, 255, 255, 255, (int)(a * 255));
        }
    return to_texture(r, s, SDL_SCALEMODE_LINEAR, SDL_BLENDMODE_ADD);
}

static SDL_Texture *make_spark(SDL_Renderer *r) {
    SDL_Surface *s = new_surface(9, 9);
    if (!s) return NULL;
    for (int y = 0; y < 9; y++)
        for (int x = 0; x < 9; x++) {
            int dx = abs(x - 4), dy = abs(y - 4);
            double a = 0;
            if (dx == 0 || dy == 0) a = 1.0 - (dx + dy) / 5.0;
            else if (dx == 1 && dy == 1) a = 0.5;
            if (a > 0) put(s, x, y, 255, 255, 255, (int)(a * 255));
        }
    return to_texture(r, s, SDL_SCALEMODE_NEAREST, SDL_BLENDMODE_ADD);
}

static SDL_Texture *make_cloud(SDL_Renderer *r, int seed) {
    const int W = 128, H = 48;
    SDL_Surface *s = new_surface(W, H);
    if (!s) return NULL;
    double cx[7], cy[7], rad[7];
    for (int i = 0; i < 7; i++) {
        cx[i] = 22 + noise01(i, 0, seed) * 84;
        cy[i] = 26 + noise01(i, 1, seed) * 10;
        rad[i] = 12 + noise01(i, 2, seed) * 12;
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double a = 0;
            for (int i = 0; i < 7; i++) {
                double d = hypot(x - cx[i], (y - cy[i]) * 1.3) / rad[i];
                double v = 1 - smooth(0.6, 1.0, d);
                if (v > a) a = v;
            }
            a *= 1 - smooth(36, 46, y);     /* flat underside */
            put(s, x, y, 255, 255, 255, (int)(a * 255));
        }
    return to_texture(r, s, SDL_SCALEMODE_LINEAR, SDL_BLENDMODE_BLEND);
}

static SDL_Texture *make_hills(SDL_Renderer *r) {
    const int W = VIEW_W, H = 160;
    SDL_Surface *s = new_surface(W, H);
    if (!s) return NULL;
    for (int x = 0; x < W; x++) {           /* far hills */
        int top = (int)(62 + 22 * sin(x * 0.011) + 10 * sin(x * 0.037 + 1.0));
        for (int y = top; y < H; y++) put(s, x, y, 58, 40, 82, 255);
    }
    for (int x = 0; x < W;) {               /* a village at the tower's foot */
        int w = 18 + (int)(noise01(x, 0, 21) * 26);
        int h = 26 + (int)(noise01(x, 1, 21) * 40);
        int roof = (int)(noise01(x, 2, 21) * 3);
        for (int i = 0; i < w && x + i < W; i++) {
            int peak = roof == 0 ? 0 : (int)((w / 2 - abs(i - w / 2)) * 0.7);
            for (int y = H - h - peak; y < H; y++) put(s, x + i, y, 38, 26, 58, 255);
        }
        for (int wy = H - h + 6; wy < H - 8; wy += 10)          /* windows */
            for (int wx = x + 4; wx < x + w - 5; wx += 8)
                if (noise01(wx, wy, 22) > 0.55)
                    for (int dy = 0; dy < 4; dy++)
                        for (int dx = 0; dx < 3; dx++) put(s, wx + dx, wy + dy, 255, 204, 120, 255);
        x += w + (int)(noise01(x, 3, 21) * 6);
    }
    return to_texture(r, s, SDL_SCALEMODE_NEAREST, SDL_BLENDMODE_BLEND);
}

bool art_init(Art *a, SDL_Renderer *r) {
    memset(a, 0, sizeof *a);
    a->player[CHAR_MINTY] = make_player(r);
    a->player[CHAR_ROLLER] = make_roller(r);
    a->platforms = make_platforms(r);
    a->wall = make_wall(r);
    a->glow = make_glow(r);
    a->spark = make_spark(r);
    for (int i = 0; i < 3; i++) a->cloud[i] = make_cloud(r, 31 + i);
    a->hills = make_hills(r);
    a->lantern = make_lantern(r);
    bool ok = a->player[0] && a->player[1] && a->platforms && a->wall && a->glow && a->spark && a->hills && a->lantern;
    for (int i = 0; i < 3; i++) ok = ok && a->cloud[i];
    if (!ok) SDL_Log("art: %s", SDL_GetError());
    return ok;
}

void art_free(Art *a) {
    SDL_Texture *all[] = {a->player[0], a->player[1], a->platforms, a->wall, a->glow, a->spark,
                          a->cloud[0], a->cloud[1], a->cloud[2], a->hills, a->lantern};
    for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++)
        if (all[i]) SDL_DestroyTexture(all[i]);
    memset(a, 0, sizeof *a);
}

/* ================================================================ drawing */

static double lerp(double a, double b, double t) { return a + (b - a) * t; }

static SDL_FColor fcol(double r, double g, double b) {
    SDL_FColor c = {(float)(r / 255), (float)(g / 255), (float)(b / 255), 1};
    return c;
}

/* Every world position goes through one snap, to the screen's real pixel grid, so the climber,
   platforms and walls move together and never slip a pixel against each other. */
static double snap_k = 1.0;

void art_set_scale(float physical_per_unit) { snap_k = physical_per_unit >= 1.0f ? physical_per_unit : 1.0; }

double art_snap(double v) { return floor(v * snap_k + 0.5) / snap_k; }

static void blit(SDL_Renderer *r, SDL_Texture *t, double sx, double sy, double sw, double sh,
                 double x, double y, double w, double h) {
    SDL_FRect src = {(float)sx, (float)sy, (float)sw, (float)sh};
    SDL_FRect dst = {(float)x, (float)y, (float)w, (float)h};
    SDL_RenderTexture(r, t, &src, &dst);
}

static void glow(SDL_Renderer *r, const Art *a, double cx, double cy, double size,
                 int R, int G, int B, int alpha) {
    SDL_SetTextureColorMod(a->glow, (Uint8)R, (Uint8)G, (Uint8)B);
    SDL_SetTextureAlphaMod(a->glow, (Uint8)clampi(alpha, 0, 255));
    SDL_FRect d = {(float)(cx - size / 2), (float)(cy - size / 2), (float)size, (float)size};
    SDL_RenderTexture(r, a->glow, NULL, &d);
}

static double altitude(double cam) {       /* 0 at the ground, 1 high up: dusk fades to night */
    double t = (VIEW_START_TOP - cam) / 30000.0;
    return t < 0 ? 0 : t > 1 ? 1 : t;
}

void art_draw_sky(SDL_Renderer *r, const Art *a, double cam, double time) {
    double t = altitude(cam);
    SDL_FColor top = fcol(lerp(34, 6, t), lerp(30, 6, t), lerp(72, 22, t));
    SDL_FColor bot = fcol(lerp(122, 22, t), lerp(72, 32, t), lerp(108, 70, t));
    SDL_Vertex v[4] = {
        {{0, 0}, top, {0, 0}}, {{VIEW_W, 0}, top, {0, 0}},
        {{VIEW_W, VIEW_H}, bot, {0, 0}}, {{0, VIEW_H}, bot, {0, 0}},
    };
    static const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, NULL, v, 4, idx, 6);

    /* stars come out as the sky darkens, and twinkle */
    for (unsigned i = 0; i < 90; i++) {
        uint32_t h = hash3((int)i, 0, 41);
        double sy = fmod((double)((h >> 11) % 2000) - cam * 0.12, 2000.0);
        if (sy < 0) sy += 2000.0;
        if (sy > VIEW_H) continue;
        double tw = 0.6 + 0.4 * sin(time * (1.5 + (h & 7) * 0.4) + i);
        int alpha = (int)((40 + (h >> 24) % 150) * (0.35 + 0.65 * t) * tw);
        SDL_SetRenderDrawColor(r, 255, 248, 225, (Uint8)clampi(alpha, 0, 255));
        float sz = (h & 3) == 0 ? 2.f : 1.f;
        SDL_FRect f = {(float)(h % VIEW_W), (float)sy, sz, sz};
        SDL_RenderFillRect(r, &f);
    }

    /* the village and hills at the foot of the tower */
    double hy = VIEW_H - 150 + (VIEW_START_TOP - cam) * 0.5;
    if (hy < VIEW_H) blit(r, a->hills, 0, 0, VIEW_W, 160, 0, art_snap(hy), VIEW_W, 160);

    /* drifting clouds, tinted from dusk pink to night blue */
    for (int i = 0; i < 9; i++) {
        uint32_t h = hash3(i, 1, 43);
        double band = 1800.0;
        double cy = fmod((double)(h % 1800) - cam * 0.35, band);
        if (cy < 0) cy += band;
        cy -= 120;
        if (cy > VIEW_H || cy < -60) continue;
        double speed = 6 + (h >> 20) % 14;
        double cx = fmod((double)((h >> 8) % 900) + time * speed, VIEW_W + 260.0) - 130;
        double scale = 1.0 + ((h >> 4) & 3) * 0.35;
        SDL_Texture *c = a->cloud[i % 3];
        SDL_SetTextureColorMod(c, (Uint8)lerp(255, 120, t), (Uint8)lerp(196, 140, t), (Uint8)lerp(214, 200, t));
        SDL_SetTextureAlphaMod(c, (Uint8)lerp(120, 70, t));
        SDL_FRect d = {(float)cx, (float)cy, (float)(128 * scale), (float)(48 * scale)};
        SDL_RenderTexture(r, c, NULL, &d);
    }
}

void art_draw_walls(SDL_Renderer *r, const Art *a, double cam, double time) {
    double off = fmod(-cam, 64.0);
    if (off < 0) off += 64.0;
    off = art_snap(off);
    SDL_FRect src = {0, 0, 64, 64};
    SDL_FRect left = {0, (float)(off - 64), (float)FIELD_LEFT, VIEW_H + 128};
    SDL_FRect right = {(float)FIELD_RIGHT, (float)(off - 64), (float)(VIEW_W - FIELD_RIGHT), VIEW_H + 128};
    SDL_RenderTextureTiled(r, a->wall, &src, 1.0f, &left);
    SDL_RenderTextureTiled(r, a->wall, &src, 1.0f, &right);

    /* inner faces: shadow falling into the shaft, then a lit edge */
    for (int i = 0; i < 10; i++) {
        SDL_SetRenderDrawColor(r, 8, 8, 20, (Uint8)(110 - i * 11));
        SDL_FRect l = {(float)(FIELD_LEFT - 1 - i), 0, 1, VIEW_H};
        SDL_FRect rr = {(float)(FIELD_RIGHT + i), 0, 1, VIEW_H};
        SDL_RenderFillRect(r, &l);
        SDL_RenderFillRect(r, &rr);
    }
    SDL_SetRenderDrawColor(r, 120, 130, 186, 255);
    SDL_FRect le = {(float)(FIELD_LEFT - 2), 0, 2, VIEW_H};
    SDL_FRect re = {(float)FIELD_RIGHT, 0, 2, VIEW_H};
    SDL_RenderFillRect(r, &le);
    SDL_RenderFillRect(r, &re);

    /* lanterns, alternating sides every 480 px of tower */
    int k0 = (int)floor(-(cam + VIEW_H + 100) / 480.0), k1 = (int)ceil(-(cam - 100) / 480.0);
    for (int k = k0; k <= k1; k++) {
        double y = -k * 480.0 - 200 - cam;
        double x = (k & 1) ? (FIELD_RIGHT + VIEW_W) / 2.0 : FIELD_LEFT / 2.0;
        double flick = 0.85 + 0.1 * sin(time * 9 + k * 1.7) + 0.05 * sin(time * 23 + k);
        glow(r, a, x, y + 12, 110 * flick, 255, 170, 80, (int)(150 * flick));
        blit(r, a->lantern, 0, 0, 8, 10, art_snap(x - 8), art_snap(y), 16, 20);
    }
}

static void fill(SDL_Renderer *r, double x, double y, double w, double h, int R, int G, int B) {
    SDL_SetRenderDrawColor(r, (Uint8)R, (Uint8)G, (Uint8)B, 255);
    SDL_FRect f = {(float)x, (float)y, (float)w, (float)h};
    SDL_RenderFillRect(r, &f);
}

/* Icicles, gum drips, vines and crystal shards under a platform. Each platform gets its own
   irregular spacing and lengths from its seed, so nothing repeats like a comb. */
static void draw_hangers(SDL_Renderer *r, int m, double x0, double x1, double y, int seed) {
    if (m != 0 && m != 2 && m != 5 && m != 9) return;
    double top = y + PLAT_H - 1;
    double x = x0 + 3 + hash3(seed, 0, 91) % 5;
    for (int i = 1; x < x1 - 5; i++) {
        uint32_t h = hash3(seed, i, 92);
        double u = (h & 0xff) / 255.0, v = ((h >> 8) & 0xff) / 255.0;
        int len;
        switch (m) {
        case 0:     /* icicles: thick at the root, thin at the tip, mostly short with a few long */
            len = 2 + (int)(u * u * 11);
            fill(r, x, top, 3, len < 3 ? len : 3, 220, 240, 255);
            fill(r, x + 1, top, 1, len, 186, 226, 252);
            if (len > 4) fill(r, x, top + 2, 2, len / 2, 168, 214, 246);
            fill(r, x + 1, top + len - 1, 1, 1, 240, 250, 255);
            x += 3 + (int)(v * 9);
            break;
        case 2:     /* gum: a sagging drip with a round blob at the end */
            len = 1 + (int)(u * u * 9);
            fill(r, x, top, 3, len, 236, 96, 160);
            fill(r, x - 1, top + len, 5, 2, 236, 96, 160);
            fill(r, x, top + len + 2, 3, 1, 210, 80, 140);
            fill(r, x + 1, top + len, 1, 1, 255, 180, 214);
            x += 6 + (int)(v * 14);
            break;
        case 5: {   /* vines with leaves */
            len = 3 + (int)(u * u * 14);
            fill(r, x, top, 1, len, 52, 132, 50);
            for (int k = 3; k < len; k += 4) fill(r, x + ((k / 4) & 1 ? 1 : -2), top + k, 2, 2, 84, 182, 70);
            fill(r, x - 1, top + len, 3, 2, 110, 210, 90);
            x += 4 + (int)(v * 12);
            break;
        }
        default:    /* crystal shards: a wide point */
            len = 2 + (int)(u * 7);
            for (int k = 0; k < len; k++) {
                int w = 4 - 4 * k / len;
                fill(r, x + (4 - w) / 2.0, top + k, w < 1 ? 1 : w, 1, 200 - 6 * k, 150 - 4 * k, 255);
            }
            fill(r, x + 1, top, 1, len / 2 + 1, 236, 210, 255);
            x += 5 + (int)(v * 12);
            break;
        }
    }
}

void art_draw_platform(SDL_Renderer *r, const Art *a, int theme, double x0, double x1, double y, int seed) {
    double sy = theme * PLAT_TEX;
    draw_hangers(r, theme, x0, x1, y, seed);
    blit(r, a->platforms, 0, sy, 8, PLAT_H, x0, y, 8, PLAT_H);
    for (double x = x0 + 8; x < x1 - 8; x += 16) {
        double w = x1 - 8 - x < 16 ? x1 - 8 - x : 16;
        blit(r, a->platforms, 8, sy, w, PLAT_H, x, y, w, PLAT_H);
    }
    blit(r, a->platforms, 24, sy, 8, PLAT_H, x1 - 8, y, 8, PLAT_H);
}

void art_draw_floors(SDL_Renderer *r, const Art *a, const Sim *s, double cam) {
    int lo = (int)floor(-(cam + VIEW_H + 20) / FLOOR_SPACING);
    int hi = (int)ceil(-(cam - 20) / FLOOR_SPACING);
    if (lo < 0) lo = 0;
    if (hi > NUM_FLOORS - 1) hi = NUM_FLOORS - 1;
    for (int n = lo; n <= hi; n++) {
        const Platform *pl = sim_floor(s, n);
        double y = art_snap(-n * FLOOR_SPACING - cam);
        double x0 = floor(pl->x0 + 0.5), x1 = floor(pl->x1 + 0.5);   /* platforms never move sideways */
        int m = art_theme(n);
        if (n == 0) {
            SDL_SetRenderDrawColor(r, 40, 34, 58, 255);
            SDL_FRect g = {(float)x0, (float)y, (float)(x1 - x0), VIEW_H};
            SDL_RenderFillRect(r, &g);
        }
        art_draw_platform(r, a, m, x0, x1, y, n);

        if (n > 0 && n % THEME_EVERY == 0) {    /* a sign above the floor where a new theme starts */
            const char *name = art_theme_name(m);
            double w = strlen(name) * 8 + 10, px = floor((x0 + x1) / 2 - w / 2);
            SDL_SetRenderDrawColor(r, 20, 18, 36, 230);
            SDL_FRect plate = {(float)px, (float)(y - 44), (float)w, 16};
            SDL_RenderFillRect(r, &plate);
            SDL_SetRenderDrawColor(r, 140, 230, 255, 255);
            SDL_RenderDebugText(r, (float)(px + 5), (float)(y - 40), name);
        }

        if (n > 0 && n % 10 == 0) {             /* floor plaque on the left wall, every 10 floors */
            char buf[16];
            snprintf(buf, sizeof buf, "%d", n);
            double w = strlen(buf) * 8 + 10, px = FIELD_LEFT / 2.0 - w / 2;
            SDL_SetRenderDrawColor(r, 20, 18, 36, 230);
            SDL_FRect plate = {(float)px, (float)(y - 8), (float)w, 16};
            SDL_RenderFillRect(r, &plate);
            SDL_SetRenderDrawColor(r, 255, 222, 140, 255);
            SDL_RenderDebugText(r, (float)(px + 5), (float)(y - 4), buf);
        }
    }
}

void art_draw_player(SDL_Renderer *r, const Art *a, const Pose *p, double cam) {
    float w = SPR_W * SPR_SCALE * p->sx, h = SPR_H * SPR_SCALE * p->sy;
    float cx = (float)p->x;                                 /* x is the body centre */
    float feet = (float)(p->y - cam) + SPR_SCALE * p->sy;   /* the sprite's bottom 2 px are empty */
    SDL_Texture *t = a->player[p->who >= 0 && p->who < CHAR_COUNT ? p->who : 0];
    float tw = 0, th = 0;
    SDL_GetTextureSize(t, &tw, &th);                        /* characters may be drawn at 1x or 2x detail */
    float fw = tw / FR_COUNT;
    SDL_FRect src = {p->frame * fw, 0, fw, th};
    SDL_FRect dst = {(float)art_snap(cx - w / 2), (float)art_snap(feet - h), w, h};
    SDL_FPoint c = {w / 2, h / 2};
    SDL_RenderTextureRotated(r, t, &src, &dst, p->angle, &c,
                             p->flip ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
}
